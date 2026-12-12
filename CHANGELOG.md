# Changelog

All notable changes to Hermes are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Add new entries under **[Unreleased]** as you work. When you cut a release,
run `scripts/bump-version.sh <major|minor|patch>` — it moves everything under
[Unreleased] into a new dated, versioned section automatically.

## [Unreleased]

### Added

- Always keep Hermes running (Linux, off by default): starts Hermes again about 10 seconds after it ends, unless it was stopped on purpose. A Hermes that keeps failing to start is left stopped after 10 tries in 5 minutes.

### Documentation

- Explain how the systemd administrator override applies to the streaming shutdown inhibitor.

### Added

- Show under the 10-bit HDR desktop on Hermes-KMS (Plasma) setting whether the running desktop uses it, needs a new login, or paused it after KWin crashed.
- Tell Hestia when an HDR stream from the Plasma desktop on Hermes-KMS will be 8-bit and why, so it can show a short notice. The host logs the same notice.
- Log a warning when a Hermes-KMS output is HDR but scanned out in 8 bits, so an HDR stream with 8-bit precision is never silent.

### Changed

- Call the Hermes-KMS virtual display backend beta instead of experimental. EVDI stays the default.
- Leave the 10-bit HDR desktop on Hermes-KMS (Plasma) setting off by default and mark it beta. Turn it on in Audio/Video to use it. Turning it on now says that it takes effect after logging out and back in.

### Fixed

- Free each framebuffer handle that KMS capture opens, once it is done with it. Capture opened new handles on every frame and every cursor change and never closed them, so for as long as the stream ran it kept old screen and cursor buffers in video memory.
- Retry UPnP port mapping after 5 seconds, doubling up to 2 minutes, when a pass could not map every port, instead of always waiting 2 minutes. After boot the router or network is often not ready on the first pass, which left the host unreachable from outside for about 2 minutes.
- Quit on the Troubleshooting page also stops the user service, as the tray's Quit does, so a service that restarts Hermes does not bring it back.
- Restart a Hermes started at boot for the login screen whenever it ends, not only after a crash, and update an existing `hermes --prelogin enable` unit at startup. A Hermes that exited cleanly stayed down until it was started by hand. Changes made by hand to the generated unit are replaced; use a drop-in.
- Stop Plasma's KWin when it is left running after its desktop session ended without a normal logout, so the login screen can take the virtual display instead of the stream failing with "Nobody is logged in".
- Warn when a Plasma logout script stops Hermes on a host set to start it at boot (`hermes --prelogin enable`). Such a script, left from an older pre-login setup, stopped Hermes at every logout, so the login screen was never streamed and Hermes stayed down. The pre-login check in the log, `hermes --prelogin status` and the web UI now name the file and how to turn it off.
- Keep HDR10+ on AV1 when the display reports HDR primaries but no mastering peak, as KWin does on a Hermes-KMS display with default settings, by assuming a 1000-nit mastering display.
- Save an app's Exit Timeout of 0 as 0, which closes the app immediately, instead of replacing it with the 5 second default.
- Send Right Alt + key as Win + key when Right Alt is mapped to the Win key, instead of Win + Alt + key. The client still reports Alt while Right Alt is held, and Hermes added it back as an extra Alt press.
- Keep device names that contain parentheses, such as "Steam Deck (OLED)", when Hermes restarts. Devices with the same name are still told apart with " (2)", " (3)" and so on.
- Keep pairing and the web UI reachable over IPv4 when Linux makes IPv6 sockets IPv6-only (`net.ipv6.bindv6only=1`). The HTTP and HTTPS listeners now turn IPv6-only off before they bind, as the streaming sockets already do.
- Offer "Save order" after Alphabetize changes the app order, instead of sometimes reporting that the apps were already alphabetized.
- Answer a client's app artwork request with a 404 or 500 when the image is missing or can't be read, instead of a 200 reply with an invalid length and no image.
- Look for the picture again when the plane KMS capture reads has been empty for a quarter of a second, as when Gamescope moves its output to another plane or the compositor restarts, instead of streaming a frozen picture until the client reconnects.
- Allow touch and keyboard reordering of apps and make it possible to drop an app at either end of the list.
- Keep a requested SDR stream in SDR when the login screen hands a Hermes-KMS display to KDE Plasma.
- A Hermes started before login now probes its encoders at startup, without touching any output, so the first client to connect at the login screen sees HEVC, AV1 and HDR instead of H.264 only and can start in HDR.
- Let the installer replace same-base Fedora Hermes-KMS packages with local RPMs built from the selected development commit, including the optional broker when installed.
- Stop the Arch package from warning that EVDI could not be loaded on hosts that use Hermes-KMS, and from printing a modprobe FATAL line where EVDI isn't installed. It says which backend to choose when Hermes-KMS is installed, and with no virtual display driver at all it points to EVDI, the default, and to Hermes-KMS (beta) for 10-bit HDR.

### Added

- Add "10-bit HDR desktop on Hermes-KMS (Plasma)" to Audio/Video, on by default. It turns Hermes-KMS's KWin GPU pairing on or off for the next login.
- Let shared Linux app launchers read pending and attached controller slots from `HERMES_INPUT_STATE_FILE` (#179).
- The Home dashboard can show the last minute of outgoing video bandwidth for each active stream. The graph is off by default and remembers the browser's preference.
- Show active streams, cached host hardware readings, Hermes uptime, and recent stream history for paired devices on Home. Active clients can show codec and reported transport metrics.
- Offer an opt-in Hermes-KMS build from upstream `main` while keeping the published driver release as the installer default.

### Fixed

- Keep the current Web UI page open when its navigation link is selected again.
- Keep GPU and memory meter fills visible in the dashboard's light theme.
- Load the Hermes logo from the packaged Web UI assets on the dashboard, sign-in, and first-run pages.
- Return an HTTP error when a packaged Web UI image or static asset cannot be served.
- Check the Hermes-KMS host render node for pre-login readiness and offer the existing read-only host access setup as an installer option for existing installations (#191).
- A Detached Plasma desktop no longer starts a second, locked KDE Wallet daemon on the user's wallet files. Apps there asked for the wallet password, two daemons wrote one wallet file, and a browser told its key was empty could replace it, leaving the main desktop's browser unable to read its saved passwords. Apps in a Detached desktop now use the host's wallet daemon, which is already unlocked; a Detached desktop starts its own only when the host runs none (from PunkUnity).
- Hermes no longer logs an error for each Hermes-KMS session card it can't open while looking for displays. Those cards are root-only until a session is given one, so the skip is logged at debug level (from PunkUnity).
- Configure read-only Hermes-KMS host access for opt-in pre-login streaming, report known Secure Boot signing blockers, and refresh stale Fedora boot images after Hermes-KMS setup.
- Preserve existing app cover art when the image download fails or returns an incomplete response.

### Changed

- Draw solid bandwidth traces, mark sampling gaps, and highlight client-reported video frame loss.
- Redesign the Hermes Web UI across the dashboard, applications, pairing, configuration, diagnostics, and sign-in pages with responsive layouts, platform-specific Hestia links, and current documentation links.
- Keep the mobile Web UI header on one line with a compact theme control and collapsible navigation.
- Use a landscape tablet icon and distinct device colors in the Paired devices list.
- Refine the Web UI with tinted cards, a purple-to-blue header, and colored icons. Add space above readiness alerts and remove external-link arrows.
- Label the pairing and client permissions tab Device Management.

## [0.8.0] - 2026-12-01

### Security
These are the fixes for
[GHSA-wcxq-hwpx-9vwj](https://github.com/Open-Pantheon/Hermes/security/advisories/GHSA-wcxq-hwpx-9vwj).
Every earlier release is affected, and so is every nightly built before it.

- Control-stream packets are checked against the bytes that arrived (from
  PunkUnity). A packet shorter than its 2-byte type made Hermes read past it
  and could end the process (the same bug as Sunshine's GHSA-c428-87f8-rrv5),
  and an encrypted message whose header claimed more bytes than were received
  was read up to 64 KB past the packet (as Wolf fixed in November). Legacy
  (unencrypted control stream) input trusted its length the same way, a
  negative one included. All three are now dropped with a warning, as are
  loss statistics, reference-frame invalidations and server commands shorter
  than their fields, which were read past the message.
- Input packets are size-checked before Hermes reads them (from PunkUnity). A
  paired client could send a packet shorter than the structure its type names,
  or a declared size beyond the bytes received, and Hermes read past it and
  batched into it, writing past the buffer; a keyboard-text packet's declared
  length was trusted the same way (the same bugs as Sunshine's
  GHSA-26q2-58j6-qmvv and GHSA-6w33-pjh7-p77c). The check runs before the
  per-client permission check, which read the packet's type first. Malformed
  packets are dropped with a warning.
- Hermes removes the Qt, GTK, GIO and GdkPixbuf module-path variables from its
  environment at startup when it runs with its file capability (from
  PunkUnity). The tray initializes Qt, which loads plugins from those paths,
  so whoever set Hermes' environment could run code with CAP_SYS_ADMIN (the
  same issue as Sunshine's GHSA-fp6g-27w5-489j). Apps Hermes starts don't
  inherit those variables either; desktop sessions normally don't set them.
- The tray icon is drawn by `hermes-tray`, a program of its own that Hermes
  starts without its capabilities, and Hermes no longer links Qt. Removing
  the module-path variables was not enough: with the GTK platform theme, Qt
  initializes GTK, and GTK loads the modules that the session's XSETTINGS or
  `settings.ini` name, by absolute path, which any process of the user can
  choose. The tray reads what to show from the local API
  (`GET /api/tray/status`) with the token the Game Mode console uses, and its
  menu calls the same API. Menu, icons and notifications are unchanged. A
  tray that crashes no longer takes Hermes with it and is started again, and
  one started before the desktop's panel is up retries for a couple of
  minutes instead of giving up. `POST /api/quit` takes
  `{"stop_service": true}`, which the tray's Quit sends.
- A PIN typed on the pairing page goes to the device it was meant for (from
  PunkUnity). Hermes gave it to whichever request was waiting first, so a
  second device pairing at the same moment could receive it (the same issue as
  Sunshine's GHSA-36ff-frg7-492f). The page now lists the waiting requests with
  their name and address and sends the PIN for the one picked (`request_id`,
  from the new `GET /api/pin/pending`); the Game Mode console sends the one it
  shows. Moonlight-based clients share a client ID, so a request still waiting
  for its PIN is only replaced or cancelled (the unauthenticated `/unpair`) from
  the same address, for two minutes, after which a device that gave up no
  longer keeps others from pairing. Neither the page nor Game Mode moves the
  PIN to a request that took the place of the one shown: the user picks it
  again, with Game Mode now showing its address too.
- `POST /api/quit` requires `Content-Type: application/json`, like every other
  state-changing web API call, so a form posted from another page on the host
  (another port is the same site, which the SameSite cookie allows) cannot
  stop Hermes. The web UI already sends it.

### Added
- A Rust 2024 Cargo workspace with C++26 module interop and browser WebAssembly
  build and test targets for contributors.
- Import Games on the Applications page (Linux; from PunkUnity): lists the games
  installed in Steam (native and Flatpak, every Steam library) and Lutris
  (native and Flatpak), and adds the ones you pick as apps that start the game
  (`steam steam://rungameid/<id>` or `lutris lutris:rungameid/<id>`, detached).
  Proton, the Steam Linux Runtime and redistributables are left out, and games
  that already have an app are marked. Nothing is added until you choose.
- Adaptive FEC parity (`adaptive_fec`, on by default; `adaptive_fec_max_percentage`,
  50; from SOVLOOKUP). The host already received the client's per-block FEC
  status (`SS_FRAME_FEC_STATUS`) and only logged it when a stream ended; it now
  sizes parity from the worst second of the last ten, asking for the smallest
  redundancy that leaves a block unrecoverable less than 0.1% of the time.
  A lossy second raises parity as soon as it is counted, lowering it waits five
  seconds so one clean second cannot start a sawtooth, and a client that has
  never reported a loss keeps `fec_percentage` as configured. A repaired block
  counts only the packets missing below the highest one received: the client
  reports it as soon as it can be rebuilt, before the rest of its parity
  arrives, so the end-of-stream loss log reads the real loss as well. Parity is
  still counted against the bitrate budget at the configured `fec_percentage`,
  so adaptive parity may briefly exceed it under heavy loss.
- Hermes names an application whose audio misses the stream (from PunkUnity).
  A stream follows the default sink unless an output was chosen for it, in
  the desktop's sound settings or remembered by the sound server for that
  application; such a stream stays on its output when Hermes makes its own
  sink the default, so the client hears nothing from it. During a stream on
  the host's sound server, Hermes now logs a warning once per application
  and output: `Audio from <app> -> <sink> does not reach the client, which
  hears <stream sink>`.
- VAAPI rolling intra refresh (`vaapi_intra_refresh`, on by default; from PunkUnity).
  The encoder refreshes a band of rows in every frame, the whole picture every
  half second, so a frame lost on the network heals on its own. Hermes then offers
  reference frame invalidation: a client that lost frames keeps decoding instead
  of freezing until a key frame, and no key frame burst follows each loss. It
  needs an FFmpeg whose VAAPI encoders have the `intra_refresh` option (a
  build-deps patch) and a driver that refreshes rows (Mesa radeonsi); otherwise
  nothing changes.
- Per-app `limit-fps` (Linux, off by default; from PunkUnity): cap what the app
  starts at the stream's frame rate, so games don't render frames the stream
  drops. Hermes sets `DXVK_FRAME_RATE` and `VKD3D_FRAME_RATE` (DXVK and
  VKD3D-Proton builds that keep their limiter, such as Proton-CachyOS) and adds
  `fps_limit` to `MANGOHUD_CONFIG` for MangoHud users, keeping their
  MangoHud.conf. Nothing extra is required, and MangoHud is never turned on.
  The previous values come back when the app ends.
- `virtual-display-layout: primary` (Linux, KDE/KWin; from PunkUnity): extend,
  with the virtual display as the primary monitor for the session. Games launched
  from Big Picture open on the primary output, so in the extend layout they
  opened on the physical monitor instead of the stream; with primary they open
  in the stream while the monitors stay on. The physical monitors keep their
  order one place down, and their priorities are put back when the session ends.
  Elsewhere it behaves like extend.
- At the end of a stream, Hermes logs the video the client lost on the way to it
  (from PunkUnity): `Client [name] lost N of M video packets (x%): … frame blocks
  repaired by FEC, … frames dropped`. Moonlight-family clients already report
  every frame block that lost packets (`SS_FRAME_FEC_STATUS`), and Hermes ignored
  those reports, so loss on the network (Wi-Fi, a slow port, a congested hop)
  was invisible on the host. Nothing is logged when nothing was lost.
- Fedora 45 packages: CI now builds `hermes-<version>-1.fc45.x86_64.rpm`,
  installs it and runs the secure-loader checks on Fedora 45 alongside 43 and 44.
- `inhibit_screen_lock` (off by default) keeps the host's screensaver and
  screen lock from engaging while a client is connected. On Linux it holds an
  inhibition through `org.freedesktop.ScreenSaver` on the D-Bus session bus and
  releases it when the last client disconnects.
- Double-NAT UPnP forwarding using the existing `upnp` setting, with ownership-aware
  cleanup on both routers and recovery of permanent rules after a restart (#126).
  Flatpak includes the MiniUPnPc XML bounds fixes for CVE-2026-110655 and CVE-2026-110656.
- `isolation_method`: pick Gamescope with a virtual display or KWin's virtual
  backend for launches that request a virtual display, next to the virtual
  display backend in the Web UI.
- Hermes checks the Hermes-KMS driver against itself and says what works
  without it ([#99], from PunkUnity). Three cases it reported wrongly or not
  at all: a driver whose render node Hermes may not open (`no_access`, until
  now shown as no driver at all), a DKMS update installed for the running
  kernel while the old release stays loaded, and a driver whose interface is
  newer than the one this Hermes knows (14). The answer appears in the
  streaming preflight (a `hermes_kms` check that warns but never fails), in
  `/api/hermes-kms/status`, in the Audio/Video tab and in the diagnostic
  report. With the EVDI backend, the preflight says what needs Hermes-KMS and
  whether a usable driver is already installed. The Audio/Video tab and the
  report also list what this session can do, feature by feature, with the
  reason and the fix.
- `isolated_hide_hid_gamepads` (off by default) gives an isolated session only
  the hidraw nodes of emulated Switch Pro, DualShock 4 and DualSense pads
  ([#95], from d3adb5). Steam reads them there and does not grab the kernel's
  gamepad, so a game reading that gamepad as well got every press twice; with
  this on, games see Steam Input's controller alone. A game run without Steam
  Input then has no controller.
- An app that runs in an isolated session on a Hermes-KMS card (Gamescope,
  or an isolated KWin desktop) gets an SDR monitor when the client asks for
  SDR. The session card advertised HDR whenever Hermes-KMS was loaded with
  `hdr_enable`, so Gamescope with Steam turned HDR on even with the client's
  HDR off. Hermes now connects that output with Hermes-KMS's SDR-only flag
  (uapi 15); with an older Hermes-KMS it connects the output as before and
  logs that it could not.
- Per-app "Force this Virtual Display setting" (`force-virtual-display`).
  Hestia's "Use Virtual Display" now does what it says: its on or off wins
  over the app's "Create a Virtual Display" (formerly "Always create"), which
  is the default for clients that don't choose. An app that forces its
  setting applies it to every client, and the log says who decided
  (`[Settings] Virtual display on for [app]: the client asked for off, but
  forced by the app.`). The shipped Gamescope Steam Session forces it.
  Clients without `session/prepare` behave as before.
- The app editor shows the app's Resolution Scale Factor, with "Force this
  resolution scale" (`force-scale-factor`). A scale the client sends (Hestia's
  Resolution Scale Factor) now wins over the app's, which applies to clients
  that send none; forced, the app's applies to every client. Before, any app
  scale other than 100% silently replaced the client's. The log names who
  decided (`[Settings] Resolution scale ...`).
- Hestia's `session/prepare` response reports `settings`: for the virtual
  display and the resolution scale, what was requested, what the launch will
  apply, and who decided, so Hestia can say when a host app overrides it.

### Changed
- The package install messages and the libvirtualhid merge handoff are in
  English; they were in Portuguese.
- Record the modularization dependency/lifecycle baseline and enable existing
  host/package checks for the dedicated modularization workstream.
- Use Hermes names for web/tray icon assets, stylesheet, restart/quit translation
  keys, remaining translated product text, and resource links. Preserve external
  protocol identifiers, existing configuration keys, and upstream credits.
- The per-app `session-type` is now `isolation-method` (`default`, `gamescope`,
  `kwin_virtual`), and `shared` is the `host-session` flag; `apps.json` is
  migrated on start. The Detached Desktop and Detached Steam entries are renamed
  unless you renamed them.
- With independent sessions enabled, a requested virtual display is now isolated
  unless the app's layout is explicitly `extend`, `mirror` or `exclusive`, or the
  app sets `host-session`. It used to need the `detached` layout.
- Emulated Switch Pro, DualShock 4 and DualSense pads keep one MAC address per
  paired client and controller number, the same in every session, seat and
  reconnection, so Steam's per-controller layouts stay applied
  (`virtualhid_stable_mac`, on by default; [#95], from d3adb5). It takes
  precedence over `virtualhid_randomize_mac`; turn it off for the previous
  per-session addresses.
- A client on a subnet the host is attached to counts as LAN, as Hestia RS
  already treats it: an IPv6 global address of the home network now gets
  `lan_encryption_mode` and the Web UI under `origin_web_ui_allowed = lan`,
  where it used to count as WAN because no private range covers it. The fixed
  private, shared and link-local ranges are unchanged, a VPN's single-address
  route (Tailscale's `/32`, `/128`) adds nothing, and the UPnP double-NAT check
  and the Game Mode console's local API token still look at the ranges alone:
  a public subnet the host shares (a PC on a cable modem shares a public `/22`
  with its neighbours) is not a private network, and the console only ever
  calls `localhost`.

### Fixed
- A launch onto the host desktop (layout extend, mirror, primary or exclusive)
  while nobody is logged into a desktop now says so and suggests a Detached
  app, instead of "Virtual display setup failed"; the log no longer calls an
  SSH login an unlocked graphical session.
- Commands Hermes starts inside a Detached (KWin virtual) desktop get the
  client's size, refresh rate and name (HERMES_CLIENT_*, APOLLO_CLIENT_*,
  SUNSHINE_CLIENT_*), as on the host desktop. The Gamescope app run there
  used 1280x800 and showed a 16:10 picture between black bars.
- Programs in a Detached (KWin virtual) desktop may block sleep and hold a
  power profile, as in a login session (polkit rule
  11-hermes-detached-allow.rules). Launch wrappers such as CachyOS'
  game-performance no longer stop the game from starting there, and switch
  to the performance profile while it runs.
- In a Detached (KWin virtual) desktop, a game launched through CachyOS'
  game-performance starts even where polkit would refuse its sleep block or
  power profile: a stand-in runs the real wrapper when allowed, and the game
  alone otherwise, saying why.
- The Gamescope Steam Session app starts in an isolated session (from
  PunkUnity). It failed with error 503 ("Compositor exited before scanout
  became ready") for two reasons. Hermes stops the desktop's Steam before an
  isolated session only when the app starts Steam, and it did not count
  `hermes-gamescope-launch`, whose `steam -bigpicture` is inside the script.
  And an isolated session of the Hermes user had no D-Bus session bus: Hermes
  removes the desktop's, and only a session with a uid of its own gets one
  from systemd, so Steam's runtime exited with "Can't find session bus" and
  took the session with it. Such a session now runs under `dbus-run-session`,
  as the KWin session already did. The app also gets Gamescope's Steam mode
  there, as a `steam` command does: auto did not count the launcher, so Big
  Picture ran without it.
- A game that starts Steam from a detached command (games added with Import
  Games, `setsid steam steam://rungameid/<id>`) now starts in an isolated
  session's stream (from PunkUnity). Hermes recognised Steam only when `cmd`
  began with `steam`, so it left the desktop's Steam running; the session's
  request went to it, and the game opened on the host's desktop and kept
  running after the stream ended.
- Stopping the desktop's Steam before a session, and starting it again after a
  nested Gamescope app, works with Flatpak Steam too (from PunkUnity). Its pid
  file is in the Flatpak's home and holds a pid from inside the sandbox, so
  Hermes left it running.
  Hermes now looks through /proc for the Steam client when `~/.steam/steam.pid`
  names none, and brings a Flatpak back with `flatpak run`.
- The Gamescope Steam Session app no longer ends within a second when a Steam
  is already running (from PunkUnity). Gamescope's own client is a new
  `steam -bigpicture`; Steam runs once per user, so it handed the request to
  the running Steam and exited, Gamescope exited with it, and the client saw
  the app quit (Hestia retried, and each retry ended the same way). Before
  starting a nested Gamescope that runs Steam, Hermes now shuts the other
  Steam down the way independent sessions already do (`stop-desktop-steam`,
  `auto`; `off` keeps it), and starts it again, in the tray, when the app
  ends. A Steam Hermes started itself is not started again. Inside a
  standalone Gamescope session (SteamOS Game Mode) the running Steam is left
  alone.
- Fix configuration of fetched Boost 1.89 Locale headers with newer CMake,
  and install libc development files for the Ubuntu package-loader CI fixture.
- Use `hermes` as the suggested username on the initial setup page.
- An EVDI virtual display no longer stalls the desktop. When the driver already
  had a frame waiting, `evdi_request_update()` returned true and sent no event
  for it, but Hermes discarded that answer and waited for an event, so the frame
  was never grabbed and its page flip never completed. On GNOME under X11 the
  whole desktop froze for seconds at a time with `flip_done timed out` in the
  kernel log. Hermes now grabs such a frame at once, and no longer repeats a
  request the driver is still answering, which logged an `Update was already
  requested` kernel warning hundreds of times a second.
- Hermes finds the connector of an EVDI virtual display again. It looked for
  the `evdi` driver under `/sys/class/drm/cardN-<connector>/device/driver`, but
  a connector's `device` link points to its card, which has no driver link, so
  the lookup always came back empty. Activating the output and exclusive mode
  then stopped with "DRM connector was not found". The driver is now read from
  the card's own device.
- The video and audio sockets no longer share one sender address while both
  wait for a packet (from PunkUnity). A client's video and audio pings arriving
  together could overwrite each other's address, so Hermes could send a stream
  to the wrong port and the stream started without picture or sound. Each
  socket now has its own (as Sunshine fixed in #6021).
- Starting a stream while the screens are asleep no longer opens an empty
  virtual display beside the desktop ([#133], from PunkUnity). KWin's power
  saving leaves every connector disabled, so Hermes found no lit monitor and
  created one. When KScreen still lists a connected, enabled output, Hermes now
  wakes the screens and streams the primary output as soon as it shows a
  picture, waiting at most 3 seconds. A DisplayPort monitor in deep sleep is
  woken with one read on its AUX channel instead, and Hermes waits until the
  compositor has lit it: woken by a modeset, it failed link training
  (`dpcd_set_link_settings ... failed` on amdgpu), dropped off and came back
  seconds later. A monitor that answers the read is not waited for. Outputs
  turned off in the display settings are left alone, so a host without a
  monitor still gets a virtual display.
- Ending a stream from the host no longer crashes Hermes (from PunkUnity).
  Hestia's stop-session request, the web UI's End session button and
  unpairing a streaming device stop the session gracefully, and that path
  sent the termination message from the web server's thread, racing the
  control thread for the session's cipher, then let the session be freed
  while the control server still listed it. The control thread then encrypted
  a message for the freed session and Hermes died with SIGSEGV. The control
  thread now sends the message itself and releases the session afterwards.
- Hermes notices when a screen layout change is not applied (from PunkUnity).
  kscreen-doctor exits 0 whatever happened, so Hermes logged layouts as
  applied when KWin had refused them ("applying config failed!", for example
  for a negative position) or when kscreen-doctor had stopped at an output it
  could not find (a waking monitor drops off the link for a moment), and its
  fallbacks never ran. Hermes now reads kscreen-doctor's output, logs what went
  wrong and treats the command as failed. A session layout that is not applied
  costs only the placement: KWin enables the virtual output by itself, and the
  stream goes on where KWin placed it.
- On KWin, touch and pen land on the monitor being streamed ([#131], from
  PunkUnity). KWin bound new touch devices to an output of its own choosing,
  so with more than one monitor a Multi touch client often did nothing. When
  Hermes captures a physical output, the touch and pen devices are now bound
  to it for the session and released afterwards.
- With no display configured, Hermes streams the desktop's primary monitor
  ([#138], from PunkUnity). Monitor numbers follow DRM plane order, not the
  desktop layout, so monitor 0 could be a KVM capture input or a dummy plug.
  On KWin, the output KScreen marks as primary is now listed first; a
  configured display number still selects the same monitor as before.
- Ending an app now stops what its detached commands started (from
  PunkUnity). Detached commands were let go as soon as they were spawned, so
  the Steam the Steam Big Picture entry opens kept running after the stream:
  its undo command only closes Big Picture. The next app that runs Steam, a
  detached Steam desktop included, then handed its launch to that Steam. On
  Linux each detached command now runs in a transient scope of the user's
  systemd manager, which Hermes stops when the app ends, after its undo
  commands. A command that only handed a request to a program already
  running, such as a Steam the user opened, leaves nothing to stop. The new
  per-app option `stop-detached` (on by default) keeps the old behaviour.
- 7.1 surround audio plays each channel on its own speaker (from PunkUnity).
  The mapping Hermes advertises is rotated to undo the rotation Moonlight
  applies, but over a fixed 6 entries, which is right for 5.1 only; 7.1
  advertised 01245367 instead of 01245673, so its last channels landed on the
  wrong speakers. The rotation now covers each layout's own channels (as
  Sunshine fixed in #6019).
- Hermes no longer locks the compositor out of a GPU (from PunkUnity). The
  kernel makes whoever opens `/dev/dri/cardN` while no one holds DRM master
  that card's master, and Hermes kept it. Start a stream while the desktop
  session is inactive (a text console, or the moment between the login screen
  and the desktop), and when the session came back logind could not hand the
  card back to KWin, so that GPU's outputs stayed frozen until the stream
  ended. Hermes now gives master back as soon as it opens a card, as logind
  and KWin do; capture never needed it. Its card descriptors are also
  close-on-exec, so launched apps no longer inherit them.
- An idle EVDI virtual display no longer keeps the encoder busy ([#132], from
  itkawa). The capture loop copied the pixel buffer and pushed it as a new frame
  on every tick, even when the driver had delivered nothing new, so an idle
  desktop was encoded at almost the full frame rate. An unchanged frame is now
  reported as not captured, and the encoder repeats the previous one at its
  minimum rate. On an idle 1280x720 desktop this went from 53 to 18 fps and
  from 22% to 9% of one thread.
- Surround audio keeps its channel order for clients that send their own
  channel mapping (from PunkUnity). Hermes gave PulseAudio that mapping as the
  capture layout, so PulseAudio reordered the samples, and the encoder then
  applied the same mapping that the client undoes, leaving them permuted
  (webOS Moonlight's 0,1,4,5,2,3, for one). Capture now always uses the
  canonical layout, as Sunshine fixed in #5743.
- Quit in the Web UI no longer crashes Hermes when shutting down takes longer
  than 5 seconds ([#136], from itkawa). `/api/quit` answered from a detached
  thread after 5 s, which then wrote to, or released, a response whose HTTPS
  server had already been destroyed. Closing an EVDI virtual display can take
  that long, and on GNOME under Wayland the quit ended in a segfault (exit 139).
  The thread now lets go of the response before the server stops.
- With more than one EVDI device, Hermes watches the connector of the card it
  opened ([#140], from itkawa). libevdi numbers devices by their DRM card
  (`/dev/dri/cardN`), but Hermes looked the same number up as the `evdi.N`
  platform device, which can be another card. It then waited for a connector
  that never appeared, and the client got a 503. The card libevdi opened is now
  checked first.
- Quieter capture logs (from PunkUnity). While a captured monitor is off or
  being reconfigured, KMS capture logged `Couldn't get drm fb for plane [0]`
  on every frame, about 60 lines a second; it now says so once, and once more
  when the picture returns. Opening the Hermes-KMS render node, which only
  root may open read-write by design, is no longer a warning on every monitor
  scan. And the note that encoder testing may log errors now comes before
  those errors, not after a configured encoder's.
- A reload of `apps.json` that fails keeps the current application list (from
  PunkUnity). One entry Hermes could not read made it re-migrate the whole
  file from scratch and write the result back, which can add back entries you
  removed, and if loading still failed the list became just "Desktop
  (fallback)"; unreadable JSON left only the built-in entries. A retry now
  re-migrates in memory without writing the file, and a reload that fails
  logs a warning and keeps the list. At startup, with no list to keep, the
  fallback Desktop is still used. (Vibepollo made the same change.)
- A frame too large for the protocol's four FEC blocks keeps as much FEC as
  still fits, instead of none (from PunkUnity). At the default 20%, frames
  over about 800 packets were sent with no parity at all, so a single lost
  packet dropped them, and they were often key frames. AMD's VAAPI encoder
  produced such frames at every bitrate tested, from 2 to 300 Mbps; a
  920-packet frame now goes out with 10% FEC.
- AMD encoders on Linux keep frames near their size budget (from PunkUnity).
  radeonsi accepts the single-frame VBV in VBR but does not hold frames to
  it, so key frames and frames after a still stretch came out many times
  over budget, too large for FEC and dropped whole when a packet was lost.
  On radeonsi, Hermes now uses CBR with the single-frame VBV, and removes
  the filler data CBR pads H.264 and HEVC frames with, so a still screen
  does not stream at the full bitrate.
- Games in a detached desktop see Steam Input's controller again (from
  PunkUnity). Hermes gives the desktop Steam's virtual pads only when the
  processes holding /dev/uinput belong to it, and counted only those in the
  desktop's own mount namespace. The Steam client runs in its runtime's
  namespace inside the desktop, so its pads stayed on the host: Steam's menus
  took the controller, the game got nothing. A process now belongs to the
  desktop when it descends from one in its namespace.
- `serverinfo` reports the host's MAC address to a client connected over an
  IPv6 link-local address. The address it reached is printed with its scope
  (`fe80::…%eth0`) and the interface's without, so the lookup compared text
  that never matched and answered `00:00:00:00:00:00`, leaving that client
  without Wake-on-LAN.
- The configuration docs give `address_family`'s real default, `both`.
- Apps that run in an isolated KWin desktop stream to a client that asks for
  HDR. Their capture refused the stream (`Private KWin capture requires SDR`);
  it now sends SDR in the 10-bit stream, as Hermes does for an SDR monitor.

[#95]: https://github.com/Open-Pantheon/Hermes/pull/95
[#99]: https://github.com/Open-Pantheon/Hermes/pull/99
[#131]: https://github.com/Open-Pantheon/Hermes/pull/131
[#132]: https://github.com/Open-Pantheon/Hermes/pull/132
[#133]: https://github.com/Open-Pantheon/Hermes/pull/133
[#136]: https://github.com/Open-Pantheon/Hermes/pull/136
[#138]: https://github.com/Open-Pantheon/Hermes/pull/138
[#140]: https://github.com/Open-Pantheon/Hermes/pull/140

## [0.7.0] - 2026-11-02

### Added
- `scripts/install.sh` installs Hermes from its GitHub releases on Arch,
  CachyOS, Ubuntu and Fedora and asks about each optional piece: the
  Hermes-KMS driver (built with DKMS, with `hermes-kms-setup` run for the
  user), experimental isolated sessions with Hermes' Gamescope build, and
  streaming the login screen (`hermes --prelogin enable`, the `input` group
  and SDDM's Wayland greeter). `--dry-run` shows what it would do. On
  Ubuntu 24.04 it says that isolated sessions through Gamescope are
  unavailable for now: Hermes' Gamescope build needs newer libwayland, libdrm
  and libxkbcommon than 24.04 ships, and is packaged for Ubuntu 26.04, Fedora
  43/44 and Arch/CachyOS.
- Same-user isolated sessions that keep out of the desktop's way, from
  d3adb5's work in [#57]:
  - each session runs its own PipeWire and WirePlumber, with no hardware and
    its own sink as its only device, so streams that ignore `PULSE_SINK` or
    pick the default sink by name stay in the session; without PipeWire it
    falls back to a sink on the host's server;
  - a client's microphone, sent with Apollo's microphone passthrough, becomes
    the session's only source (`stream_mic`);
  - `isolate-devices` and `isolate-sound` (per app, `auto`/`on`/`off`) give a
    session a private `/dev` in its own mount namespace, holding only its
    client's devices and the Steam Input pads made inside it, and no
    `/dev/snd`; Hermes needs `cap_sys_admin,cap_mknod,cap_sys_chroot+p`, and
    `auto` runs without isolation when they are missing;
  - `stop-desktop-steam` (per app; `auto` when the command runs `steam`)
    shuts down a Steam running on the desktop first, since Steam runs once
    per user and hands a second launch to the running client;
  - with a fixed gamepad type, the client's gamepads are plugged in when the
    stream starts rather than on their first input;
  - the host's Discord IPC sockets are linked into the session's runtime
    directory, so Rich Presence works;
  - `74-hermes-session-acl.rules` opens a session seat's input devices,
    hidraw included, to the session user, and Steam Input pads made inside a
    session take its seat instead of the desktop's.
- Linux applications can now use a `Detached (preserve physical monitors)`
  virtual-display layout. On KDE/KScreen, Hermes enables and positions only the
  virtual output and does not issue layout changes for the physical outputs,
  giving a remote client its own display target within the existing desktop
  session while preserving the local monitor configuration. Existing
  Auto/Extend/Mirror/Exclusive behavior is unchanged. GNOME/Mutter retains its
  full-layout path because its DisplayConfig API applies monitor layouts as a
  complete configuration.
- Linux applications can optionally unlock the existing host graphical session
  before launch. When enabled per application, Hermes asks systemd-logind for
  the user's active graphical session, checks its lock state, and requests an
  unlock only when needed. The option is off by default because it unlocks the
  entire host desktop, not only the streamed display; failure is non-fatal and
  application launch continues normally.
- Experimental support for PyroWave, the intra-only wavelet codec Valve uses
  for Steam Remote Play, for Hestia clients on a high-bandwidth LAN. It is
  offered only when Hermes is built with the optional `pyrowave-shared`
  library and `pyrowave` is enabled, and streams SDR YUV 4:2:0. On Linux the
  captured frame is converted to YCbCr on the GPU and read by the encoder
  through Vulkan: in place on a VAAPI (AMD, Intel) host, and after an upload
  from the CPU copy Hermes-KMS displays use on NVIDIA. Measured on an RX 6700
  XT, a 1080p frame takes 0.55 ms from capture to bitstream in place and
  1.7 ms through the upload, against 7.3 ms when converted on the CPU, which
  remains the fallback. A frame larger than forward error correction can
  cover (about 1.2 MB, so above roughly 550 Mbps at 60 fps) is sent without
  it.
- Experimental: a Linux host that boots with no monitor and no autologin can
  stream its login screen ([#61]). Started before anyone has logged in, Hermes
  brings up its virtual display when a client connects, the greeter draws on
  it, the client types the password, and the same stream carries on into the
  desktop. Two things stood in the way. With no session there was nothing to
  configure the new output through, so the launch gave up at once; Hermes now
  waits for whatever owns the seat to light it. And the temporary display
  that probes the encoders at startup took SDDM's greeter down with it, since
  that greeter exits when its last output goes away and is not restarted;
  with no monitor and no session the probe now waits for the first client.
  For the same reason a display removed before login - the application quit
  from the client, or a launch that failed - no longer takes the output away
  from the greeter: Hermes keeps it connected, hands it to the next session,
  and releases it once someone has logged in. A Hermes started before login
  has none of the session's environment, so it could launch nothing into the
  desktop or change its layout; about fifteen seconds after the last client
  disconnects it now restarts itself with the environment the session
  published. Both have been run on real hardware for the common case - the
  application quit at the login screen, then a login and a disconnect - and
  in a virtual machine only for a launch that fails and for a logout.
  It is off until asked for: `hermes --prelogin enable` writes a copy of the
  packaged unit that starts with the user manager and turns lingering on, and
  `hermes --prelogin status` - like a banner on the Web UI's home page -
  lists what else is in the way. That is whatever lies outside Hermes: a
  greeter that lights a new output by itself (SDDM's Wayland greeter, not its
  X11 one), and devices Hermes can open with nobody on the seat. It still has
  limits that matter on a machine you cannot otherwise reach: until that
  restart, during the stream you logged in through, Hermes cannot launch
  applications or change the layout, and a display kept for the greeter stays
  at the greeter's resolution. The steps and the limits are in
  [Getting Started](docs/getting_started.md). Run so far on KDE Plasma with
  SDDM and Hermes-KMS only.
- Linux: an independent `desktop` session is now the user's own Plasma
  desktop, detached (`hermes_kms_session_compositor = plasma`, the new
  default; `weston` and `labwc` remain as opt-in fallbacks, and a Plasma
  failure says so). It runs as
  the same user with the same home, files and settings, in a transient unit of
  the user's systemd manager with a private D-Bus and runtime directory, on a
  stock KWin virtual output. It has no DRM device or libinput, so it never wakes
  or rearranges a physical monitor and the keyboard and mouse at the machine
  never reach it; PowerDevil does not run inside it. Hermes captures it through
  KWin's screencast protocol over PipeWire and drives its keyboard, mouse and
  touch through KWin's fake-input protocol, over explicit sockets with no
  fallback to the host desktop. Frames are copied through system memory, and
  the session is SDR only. Requires Plasma 6 and plasma-wayland-protocols 1.23
  or newer at build time.

### Changed
- Experimental isolated application sessions hand Gamescope the session's own
  Hermes-KMS card to scan out on ([#57]). Upstream Gamescope scans out on the
  GPU it renders with - the host's - so Hermes now asks `gamescope --help`
  which option the build takes (`--prefer-drm` from
  ValveSoftware/gamescope#2220, or a downstream `--drm-device`), passes the
  card with it and in `GAMESCOPE_PREFER_DRM`, and refuses to start a build
  that takes neither instead of letting it open the host's display.
  `HERMES_ISOLATED_GAMESCOPE_DRM_FLAG` forces an option (or `none`) for a
  build whose usage text does not list it; the process-wide
  `HERMES_ISOLATED_GAMESCOPE_DRM_DEVICE` is no longer read, since every
  session has a card of its own. Gamescope also starts with
  `WLR_LIBINPUT_NO_DEVICES=1`, because the session seat has no devices until
  the stream starts.
- Isolated application sessions take three per-app settings ([#57], from
  d3adb5): `gamescope-steam-mode` (`auto`, the default, turns on Gamescope's
  Steam mode - `-e` and a second Xwayland - when the command runs `steam`;
  `on`/`off` force it), `gamescope-args` (replaces the default
  `--expose-wayland --force-windows-fullscreen`), and `first-frame-timeout`,
  how long the session has to show its first frame. That default rises from
  5 to 30 seconds for application sessions, since Steam's gamepad UI
  regularly took longer and failed a launch that was only slow. The
  process-wide `HERMES_ISOLATED_GAMESCOPE_STEAM_MODE` switch still forces
  Steam mode on as an override.
- Isolated sessions prefer Hermes' own Gamescope build
  ([Open-Pantheon/hermescope](https://github.com/Open-Pantheon/hermescope), branch `hermes`),
  installed beside the system's Gamescope in `/usr/lib/hermes-gamescope` (or
  `/opt/hermes-gamescope` for a source build); `HERMES_GAMESCOPE` names a
  binary outright. The session's `PATH` and `VK_ADD_IMPLICIT_LAYER_PATH` point
  at that build's `gamescopereaper` and WSI layer.
- An isolated stream no longer shows Gamescope's cursor when a client
  connects ([#57], from d3adb5). Hermes no longer nudges the mouse for an
  isolated session, and drops the +1/-1 wiggle Moonlight-based clients send
  right after connecting when it is the session's first mouse input
  (`isolated_ignore_mouse_wiggle`, on by default).
- Linux gamepad backend policy is now configurable. Auto keeps Xbox controllers
  on uinput for ordinary rumble without hidraw access; native HID remains an
  explicit option for trigger rumble and battery. PlayStation/Switch retain
  native HID, and input-events-only Auto emulates Xbox Series.
- Linux controller selection now offers all seven libvirtualhid profiles.
  Automatic Xbox/unknown-controller selection uses Xbox Series; explicit
  `xone` remains available. PlayStation MAC policy is now named
  `virtualhid_randomize_mac`, with both former DS5-specific keys accepted.
- Linux virtual input now uses the pinned Open-Pantheon/libvirtualhid fork for the
  complete stack: keyboard, relative and absolute mouse, high-resolution
  scrolling, Xbox One/Switch Pro/DualSense controllers and their feedback,
  multitouch, and pen/tablet input. The Inputtino submodule and adapter were
  removed. Private Hermes-KMS sessions keep independent runtimes and physical
  identities; udev now propagates a UHID controller's `hermes-kms-N` identity
  to its event, joystick and hidraw children so controllers remain on the same
  isolated seat as that session's keyboard, mouse, touch and pen devices.
- A session that asks for a virtual display now fails to start when that
  display cannot be set up, instead of streaming a physical monitor ([#58]).
  This holds for every way of asking for one (the application's
  virtual-display setting, the client's virtual-display option, a client set
  to always use one, headless mode, and a host with no active display) and for
  every way the setup can fail: no working virtual-display driver, a display
  created without a name, or a compositor that does not activate the output.
  Hermes-KMS already refused the physical monitor in that last case; an EVDI
  output now does too, where it used to stream the physical display behind a
  warning in the Web UI, and that warning is gone. The launch error says the
  virtual display failed, both to clients that show the host's message and
  when launching from the Web UI; Artemis still shows only the error code.
  Sessions that do not ask for a virtual display are unaffected.
- Getting Started now covers installing Hermes natively on Bazzite and other
  Fedora Atomic images, layering the Fedora package with `rpm-ostree`, with the
  EVDI and Hermes-KMS steps that go with it ([#101]). The headless container
  stays documented as the alternative.

### Fixed
- The Audio/Video tab no longer goes blank when independent client sessions
  are enabled ([#98], [#96]). The isolated-sessions warning named
  `hermes-kms-seatd@N.service` with a bare `@`, which vue-i18n reads as a
  linked message and refuses to compile, taking the whole tab down. It is
  escaped again; a translation that fails to compile is now shown as written
  instead of hiding its page, and a test compiles every string of every locale
  so the next one fails the build.
- The `.deb` and `.rpm` packages load EVDI at boot with one device ([#100]), as
  the Arch package already did, so the default virtual-display backend works
  without a manual `modprobe evdi`, including on image-based systems such as
  Bazzite that ship EVDI prebuilt. A system without EVDI only logs that the
  module is missing.
- Apply and verify requested Detached resolution and refresh rate at startup and resume, keeping KWin output settings private.
- Disable BlueDevil autoload only in private Detached desktops to prevent
  repeated OBEX startup attempts, leaving host Bluetooth configuration unchanged.
- Detached's private KWin connections are opened by the unprivileged session
  helper, so KWin can identify and authorize them when the packaged Hermes
  retains file capabilities for ordinary KMS capture and session isolation.
  The main process keeps its capabilities and KWin's permission checks remain
  enabled.
- Initialize stream state before publishing it to the control thread and cancel initial audio/video ping waits promptly when a session stops, preventing premature timeouts and teardown watchdog crashes.
- Experimental isolated Gamescope sessions now wait for the private audio
  graph's actual sink/source defaults and live session manager before starting
  applications, instead of treating a socket file as audio readiness. Session
  clients explicitly select their private output/input rather than inheriting
  desktop defaults. Partial startup is covered by cleanup before resources are
  acquired, and stopped private audio children are reaped.
- Isolated-session liveness queries and launch/resume checks no longer hold the
  global runtime registry while waiting for the account broker. Per-app
  Gamescope flags cannot replace the session-owned KMS card, backend, mode
  or connector.
- Client microphone packets no longer stop at the first session sharing an IP
  address when that session's key fails to decrypt. Routing validates Opus,
  rejects ambiguous CBC matches and binds the source endpoint after a unique
  match. Microphone receive observes shutdown without depending on traffic,
  and its socket receives the same inheritance protection as video/audio.
- Resuming an isolated session took the host's audio ([#57], found by d3adb5
  as well). The stream
  looked the session's sink up by its own launch id rather than the one the
  session was started with, found nothing, and took the host path, which
  moves the host's default sink onto the stream's virtual sink. A resumed
  stream now captures the session's sink, as the first one did.
- The libvirtualhid integration workflow separates pure unit checks from a
  kernel-device job, which also exercises an unprivileged SDL consumer with
  per-device ACLs and rejects access to another seat's gamepad.
- Linux pen/touch capability advertisement and native packet handling now
  respect input policy and backend availability. Stream cleanup releases
  remapped keys, the fifth mouse button, controller input and active pen/touch
  state only on the owning context. Startup controller probing now passes
  the owning input handle rather than casting the backend payload.
- Linux clipboard helpers (`wl-copy`, `wl-paste`, and `xclip`) now close all
  inherited non-standard descriptors before execution. The [#71] reporter's
  socket listing identified a background `wl-copy` retaining video, control,
  and audio ports after Hermes disconnected, preventing the next connection.
  Video/audio sockets also receive explicit inheritance protection, and a
  failed clipboard writer can no longer terminate the host with SIGPIPE.
- Stream startup now destroys partially initialized shared resources on failure,
  releasing sockets before a retry. ENet control sockets are marked close-on-exec
  on POSIX hosts so executed helpers cannot retain the port, and shutdown
  explicitly releases the control host after its threads finish. Connection
  failures report the OS error instead of assuming every failure is a port
  conflict. This hardens the reconnect path investigated in [#71]; validation
  against the reporter's setup is still pending.
- The Hestia `capabilities` endpoint reports the real Hermes version in
  `server_version` (the same one the web UI shows, e.g. `0.6.0`) instead of a
  fixed `0.1.0-hermes`, so Hestia clients display the installed version.
- Hermes opens Hermes-KMS control/capture render nodes with `O_RDONLY`. Updated
  Hermes-KMS udev policy grants the active or configured consumer read-only
  access, which still permits every private capture ioctl and exported fd but
  makes Chromium/Electron's `O_RDWR` GPU probe skip this capture-only device.
  This prevents Chrome, Discord and other Electron applications from freezing
  when Hermes-KMS registers before the real GPU ([Hermes-KMS #13]).
- Hermes no longer waits without limit for `kscreen-doctor`. A call that did
  not return held the lock every virtual display needs, so Hermes neither
  finished starting nor accepted a session. Each call now has ten seconds,
  after which it is stopped and Hermes carries on without that layout step.
- Hermes started with display variables left over from a session that has
  ended - a lingering user manager can keep them - now ignores them and starts
  as if nobody were logged in. Qt aborts a process whose display variables
  point at nothing, and Hermes' tray is Qt.
- A Linux host with no monitor lit now uses a virtual display on its own, at
  startup and for every session ([#61]). Hermes asked whether a monitor was
  present through an interface only Windows implements, so on Linux the answer
  was always yes. Startup probed the encoders against nothing, logged the fatal
  "Unable to find display or encoder during startup" that the Web UI shows as a
  startup error, and only then fell back to a temporary virtual display. Even
  then the probe was never pointed at that display and opened whichever output
  capture picks by default. A session that did not itself ask for a virtual
  display failed to start. Hermes now reads each monitor connector's state
  from the kernel. When none is lit, it goes straight to a virtual display and
  probes on that one. A monitor that is switched off but still connected and
  driven counts as present, as does any setup where the kernel cannot see the
  monitors, such as NVIDIA without modesetting under X11.
- Linux: starting Hermes no longer wakes the monitors. When no screen could
  be opened for the startup encoder probe - every monitor asleep, typically -
  Hermes created a temporary virtual output instead, which the compositor
  treats as a monitor being plugged in and wakes every display for; the
  power manager does not count that as activity, so the screens could stay
  lit for the full idle timeout. Encoders are now validated on a display with
  nothing behind it, since validation only ever encodes synthetic frames.
- Linux: streams are encoded on the best GPU in the machine rather than the
  first one the kernel lists. Without `adapter_name`, Hermes ranks every real
  GPU by the video it can encode through VAAPI - AV1, then HEVC Main10, HEVC,
  H.264 - with more video memory breaking a tie, so a dedicated card wins over
  an integrated one; NVENC streams prefer an NVIDIA GPU. The startup encoder
  probe, Hermes-KMS streams and system-memory capture all use the same
  choice, which also means the codecs Hermes advertises are the
  ones the stream's GPU can encode. Previously that was `renderD128` in some
  paths and the first GPU in others, and render-node numbering can change
  between boots.
- Touch and pen now land where they are aimed on a host with more than one
  monitor. Their coordinates were measured against the whole desktop, while
  KDE and GNOME map such a device onto a single output, so every touch fell
  short of the point by the ratio between the two: on a 2560-wide streamed
  output inside a 6000-wide desktop, the middle of the client's picture
  landed a fifth of the way across, about three inches out on a 12" tablet
  ([#50]). Where the session binds the device to the streamed output, the
  coordinates are now relative to that output; where it spans the desktop
  instead, as on X11 and wlroots, the output's offset within the desktop is
  added, which had been missing as well. KDE's absolute pointer still covers
  the whole live desktop, but no longer includes the empty region left behind
  by a physical output disabled for an exclusive session; that region shifted
  Artemis's "absolute touch" cursor about three inches to the right in the
  same reported layout.
- The touch and pen binding under KDE now also picks up devices that already
  existed when the display was activated - a client resuming its session, or
  a launch that raced it - instead of only those announced afterwards. The
  initial enumeration now completes before its D-Bus event thread starts;
  running both over the same bus made every connection wait for the 25-second
  method timeout.
- The `.deb` and `.rpm` packages ship the application menu entries, the icons
  and the systemd unit again. Both were assembled file by file in CI, and that
  list only ever had the binary and the web assets on it, so everything the
  project installs through CMake was left out: on Fedora the package had no
  menu entry, no icon and no user service at all, which is a Hermes that
  installs and then cannot be found or started; on Ubuntu the entry was there
  but pointed at an icon the package did not carry, and its hand-written unit
  was wanted only by `xdg-desktop-autostart.target`, which Game Mode sessions
  never activate ([#52]). Both packages are now staged from the project's own
  install rules, the way the Arch package already was, and the staging refuses
  to produce a tree that is missing any of them.
- Touch and pen input now land on the streamed display under KDE. KWin binds a
  touchscreen or a tablet to one output, and with nothing configured it picks
  the built-in panel, an output whose physical size matches the device's, or
  simply the first one - never the virtual output being streamed. Hermes now
  binds each of its touch and pen devices to the streamed output through KWin's
  D-Bus interface as the device appears, and puts back the binding KWin stores
  in `kcminputrc` when the display goes away. Like the GNOME layout watch, this
  needs libsystemd at build time.

  The devices of concurrent sessions share their names, so a new client's
  devices follow the display activated last; a running session's devices keep
  their output when another one starts.

  The user-bus connection now also works in packaged builds. Their
  `cap_sys_admin+p` file capability puts the process in secure-execution mode,
  where libsystemd deliberately hides the environment variables used by
  `sd_bus_open_user()`. Hermes falls back to the standard per-user bus address
  derived from its real uid. This also restores GNOME's D-Bus layout watch.

[#96]: https://github.com/Open-Pantheon/Hermes/pull/96
[#98]: https://github.com/Open-Pantheon/Hermes/pull/98
[#100]: https://github.com/Open-Pantheon/Hermes/pull/100
[#101]: https://github.com/Open-Pantheon/Hermes/pull/101

## [0.6.0] - 2026-09-22

### Notice

- **Independent client sessions are being re-evaluated and are not recommended.**
  The prototype behind `hermes_kms_isolated_sessions` will change in ways that
  are not backwards compatible; a setup built on it now is likely to need
  rebuilding. What is known to be broken or unfinished, beyond the experimental
  label it already carried: a session composites in software rather than on the
  GPU, because neither compositor Hermes ships a profile for can be given a
  render node separately from its display device on a Hermes-KMS card; nothing
  bounds what a session may consume, so one client can starve the host; a
  session that was given a Unix account of its own still hears the host's audio;
  and Remote Input is disabled. A full desktop and simultaneous real clients
  have not been validated. The pieces below still landed and are still worth
  having - they are what the re-evaluation is being done on top of - but the
  feature as a whole is not ready to be used.

### Security
- The Game Mode console's bearer token is now rejected for WAN peers even when
  normal Web UI password/cookie logins are configured to allow WAN access. The
  token remains valid from this machine and private/local networks.

### Added
- Add frame-associated Hermes-KMS HDR10 capture, ten-bit pixel conversion and NVENC upload, with explicit SDR/HDR transition handling and validation tools.
- A client that asks for HDR on a Hermes-KMS output that cannot provide it (a driver loaded without `hdr_enable=1`, or one that does not report frame colour) streams SDR with a warning instead of being refused with a 503.
- The host log now says when a client stops being reachable. A client sends a
  ping every 100 ms besides its input, so Hermes reports every gap of 150 ms or
  more in what it receives ("sent nothing for 657 ms while the host kept
  streaming"), notes when a key-frame request follows such a gap, and
  summarizes the gaps when the session ends. Until now a stream that stuttered
  and lost audio together left nothing in the host's log to show that the
  client's network link, not the host, had stopped: in one such HDR session
  every key-frame request came a few milliseconds after the client had gone
  silent for up to 660 ms, over and over, while the host's audio and video
  never paused.
- NVIDIA sessions on a Hermes-KMS display accept 10-bit scanout and can encode
  10-bit video. The CPU-copy capture used to stop with "unexpected frame
  layout" as soon as the compositor scanned out XRGB2101010, XBGR2101010 or
  their alpha variants, and its CUDA converter wrote NV12 only, so NVENC on
  this path could never produce Main10. The converter now decodes packed
  10-bit pixels in CUDA and writes P010 as well as NV12, keeping all 1024
  levels of each channel, and the cursor is blended at 10 bits. A change of
  scanout format restarts capture instead of feeding the encoder the wrong
  layout. With a driver that reports frame colour (Hermes-KMS UAPI 14), a PQ
  output is streamed as HDR10 through the same CUDA converter; HDR on NVIDIA
  no longer goes through an OpenGL context and a GL/CUDA interop step on every
  frame.
- `HERMES_KMS_FORCE_CPU_COPY=1` sends VAAPI sessions on a Hermes-KMS display
  through the CPU-copy capture NVIDIA sessions use, instead of the zero-copy
  import. It exists for testing: the NVIDIA path can now be exercised and
  measured on AMD and Intel hardware.
- A GNOME session now notices the desktop layout changing under it. Every
  decision the display backend makes — which mode to drive, where the output
  sits, what the offsets for absolute input are — comes from reading the monitor
  state once, and GNOME rewrites that layout for reasons that have nothing to do
  with streaming: another monitor plugged in, the Displays panel opened, a
  stored configuration reapplied after a resume. The offsets then go quietly
  wrong and the pointer goes back to landing in the wrong place, with nothing
  failing. Hermes now holds a live subscription to `MonitorsChanged` over sd-bus
  and, when the change actually moves an output or alters a mode, reinitialises
  capture — which re-resolves the geometry and republishes the touch port
  through the path that already exists for a resolution change, rather than a
  new one of its own.

  It deliberately does not put the layout back. If the mode or the position
  changed, something — very likely the person at the keyboard — wanted it that
  way, and a session that keeps overwriting the display settings while someone
  is trying to change them is worse than one that follows. Unrelated
  notifications are ignored by comparing the configuration a restore would
  submit, so a backlight or privacy-screen change costs nothing. libsystemd is
  an optional build dependency: without it everything else still works and a
  mid-session change goes unnoticed, as before ([#22]).

- Touch and pen input now land on the streamed display under GNOME. Mutter
  routes an absolute pointer over the whole desktop, but binds a touchscreen or
  a tablet to one monitor, and with nothing configured it guesses: by EDID, by
  the device's physical size, and failing both a touchscreen falls back to the
  built-in panel. So a client's touches went to the laptop screen, or stretched
  across the whole desktop on a machine with no built-in panel - never to the
  output being streamed, and with nothing in any log to say so. Hermes now
  writes GNOME's per-device `output` key for its own virtual touch and pen
  devices, naming the virtual monitor's EDID, and restores whatever the key held
  before when the session ends.

  Two things worth knowing. The key is addressed by the device's vendor and
  product ids, which every Hermes device shares, so it is one binding per host
  rather than per session: with concurrent sessions it points at whichever
  output was activated last. And a binding left behind by a crash is harmless -
  it names a monitor that no longer exists, so nothing matches it and the device
  behaves as it did before - which is why this has no recovery file, unlike the
  display layout. A monitor whose EDID carries characters that would need shell
  escaping is refused rather than escaped; the cost is the fallback placement
  that was there anyway ([#22]).

- Exclusive mode and mirroring now work on GNOME. Both were recorded as
  impossible there, which was wrong: `ApplyMonitorsConfig` takes the complete
  list of logical monitors and Mutter disables every connected monitor absent
  from that list, so handing the desktop to the virtual output is a
  configuration naming only it. Hermes captures the layout it found, submits the
  new one to Mutter's own `VERIFY` before applying it as temporary, and submits
  the captured layout again when the session ends. Before the monitors go dark
  it also writes a physical-only layout to
  `$XDG_STATE_HOME/hermes/saved-mutter-layout` and replays it at the next start,
  so a crash mid-session cannot leave a desktop with every screen off. The saved
  layout deliberately omits the virtual connector, which after a crash usually
  no longer exists - and a configuration naming a monitor Mutter cannot find is
  rejected outright, which would defeat the point of the file.

  Mirroring is not the same operation it is on KDE. KWin clones by overlapping
  the virtual output with the primary one; Mutter refuses overlapping logical
  monitors and clones by putting both connectors in a single logical monitor,
  which it accepts only when both advertise the same mode size. So a mirrored
  GNOME session runs at the physical monitor's resolution rather than the one
  the client asked for, and where the virtual output does not advertise that
  resolution Hermes says so and keeps the extended layout rather than applying
  something else. The session assessment and the Audio/Video panel now report
  exclusive mode as available on GNOME instead of unsupported ([#22]).

- A per-app `virtual-display-layout` field in apps.json (`auto`, `extend`,
  `mirror`, `exclusive`). It decides where a session's virtual display sits:
  `mirror` overlaps the primary output so the desktop - including windows the
  compositor places there, such as a nested Gamescope - is cloned into the
  stream; `exclusive` hands the desktop to the virtual display for the
  session; `extend` forces the default side-by-side placement; `auto`
  follows the global "Use the Virtual Display exclusively" setting.
- A session compositor profile for labwc, which does not yet help a Hermes-KMS
  session and says so. Hermes shipped one profile, weston, and weston
  takes KMS nodes only - for its display device and for its rendering device
  both. The sole KMS node backed by a real GPU belongs to seat0, which is the
  one seat a session on a private DRM seat cannot open, so every isolated
  session composited on llvmpipe. That was documented as a limitation because
  weston has no way to express the split; wlroots does. It takes the display
  device and the render device separately, and a render node carries no seat
  assignment, so the session scans out on its own Hermes-KMS card and renders on
  the real GPU. `hermes_kms_session_compositor = labwc` selects it.

  What made it a profile rather than a patch was already there; two things were
  missing. wlroots opens DRM devices through libseat, whose logind backend
  resolves the calling process's own logind session - and a session started as a
  transient unit has none, on a seat that is not seat0 in any case. The profile
  asks for libseat's noop backend, which opens the path directly; the permission
  to do so is the per-card `access_uid` the driver already sets to the session's
  account, and DRM master follows from being the first to open a card nobody
  else holds.

  And labwc reads a directory rather than a file, so a profile can now name a
  file inside one - the directory is created, made traversable by the session
  account, and reaches the command line as `{config_dir}`. What Hermes writes
  into it is labwc's `autostart`, which pins the mode the client asked for with
  `wlr-randr`. That is the same workaround weston.ini carries and for the same
  reason: Hermes-KMS up to 0.5.0 marks two modes preferred, so a client asking
  for 1280x720 gets a 1080p session unless the mode is named. It is best-effort
  and `wlr-randr` is not in `requires` - a session that comes up at the wrong
  resolution is worth having, and one that refuses to start because a helper is
  missing is not.

  What a guest run then showed is that the blocker moves rather than lifts.
  labwc does open the private-seat card - `LIBSEAT_BACKEND=noop` answers the
  seat question - and does accept the render split, and does run the generated
  autostart. It then fails every swapchain, because wlroots allocates an
  output's scanout buffers through GBM on the *display device's own* render
  node: the kernel pairs `/dev/dri/cardN` with a `renderDN` of the same driver,
  and Hermes-KMS's is capture-only with no Mesa driver behind it, so Mesa falls
  back to kms_swrast and allocates with `DRM_IOCTL_MODE_CREATE_DUMB`, which the
  kernel refuses on any render node. weston never meets this because it
  allocates dumb buffers on the card node, where they are permitted - which is
  the same reason it ends up on llvmpipe.

  So the profile ships as what it is: correct for a KMS device whose render node
  Mesa can drive, and documented at the top of the file as not that for
  Hermes-KMS. `weston` stays the profile to use there, and closing this needs a
  driver that exposes a render node Mesa can drive, or none at all - not
  anything in Hermes. The `labwc.conf.example` that described the route nobody
  had taken is gone; taking it is what found the wall at the end of it.

  The render node handed to a session compositor is now chosen the way the
  capture path chooses one, rather than by a second heuristic that was wrong in
  the same way. "The first node that is not ours" follows module load order, so
  on a hybrid machine it is as likely as not a card whose driver Mesa cannot
  load - which opens like any other and fails only at the first allocation, by
  which point the compositor is up and the session is black. A candidate now has
  to survive allocating a throwaway buffer before it is believed, and
  `adapter_name` is honoured first, so a machine where the search still guesses
  wrong has somewhere to say so.

- Hermes speaks `ext-image-copy-capture`, the protocol that replaced
  wlr-screencopy. A session is capturable only through a protocol its
  compositor implements, and wlr-screencopy is a wlroots protocol: Hyprland,
  labwc and sway offer it, and the compositors that never did - GNOME among
  them - had no capture path here at all. The new backend is what those
  sessions are captured through.

  Nothing that works today moves. Where a compositor offers both, screencopy
  stays the default, because every deployment on it is on that path already and
  a working stream is not worth trading for a newer protocol.
  `HERMES_WAYLAND_CAPTURE=icc` or `=screencopy` forces one, which is how the
  other gets tested on a session that offers both.

  The two are asked for a frame differently, and the difference shows in the
  logs. Screencopy negotiates a buffer per frame; an image-copy-capture session
  negotiates once - size, format and the modifier list - and then hands out
  frames, so a frame arrives only when the output is next presented. A desktop
  with nothing moving on it therefore produces no frame, which reaches the
  encoder as a timeout and re-sends the previous one, exactly as an idle
  screencopy capture does.

  Two things the protocol gives that screencopy could not. The compositor names
  the DRM device it renders on, which is the question `init_gbm()` otherwise has
  to guess the answer to on a machine with two GPUs - it is taken as the answer,
  after the same allocation probe every other candidate gets, so a compositor
  that names a device nothing can allocate on still falls through to the search.
  And it offers format modifiers, which on AMD means the buffer that comes back
  can have more than one plane; every plane is shared, because a compositor
  handed only the first plane of a compressed buffer fails the frame with no
  reason attached and nothing to say a plane was missing.

  The protocol sequence follows Dregu's draft for upstream Sunshine
  (LizardByte/Sunshine#4788), credited in the source beside the three places
  this departs from it. Reported in #29.

- A console for Game Mode, `hermes-gamemode`, added to Steam as a non-Steam
  shortcut and launched from the library like a game. A machine that boots
  straight into Game Mode has no desktop to open the web UI on and no keyboard
  to type a password into, and the two things Hermes occasionally needs from
  the person who owns it - the PIN for a new device, and a restart - were
  reachable only by leaving Game Mode for a desktop, which is the one thing an
  appliance should never ask.

  It is a window, so it is a separate program from the streaming host: a
  service has no business owning a window, and a console that crashes must not
  take a stream down with it. It costs no new dependency - Qt is already
  required by the tray and libcurl by the host.

  Everything is a large button in a single column or a single grid, so the
  D-pad moves between controls and `A` presses, and the same layout is usable
  when Steam Input presents the controller as a mouse instead. Nothing here
  opens a gamepad device, so it needs no permissions and behaves identically
  once a keyboard is plugged in. When a device is waiting to pair the console
  notices on its own and offers a numeric keypad for the four digits, rather
  than expecting somebody to go looking for the pairing screen.

  It authenticates with a token Hermes now publishes at
  `$XDG_RUNTIME_DIR/hermes/local-api.token`, mode `0600`, created private
  before it is written and removed at shutdown. A process that can read it
  already runs as the user who owns Hermes' credentials file, config and
  process, so the token grants nothing that was not already available - it
  removes a password prompt, not a boundary. Requests carrying it are still
  subject to the same origin check as any other, and the token is never
  accepted over anything but the existing HTTPS listener.

  `GET /api/gamemode/status` answers the whole screen in one call, including
  `pending_pair`, which is true only while a client's request is parked waiting
  for its PIN.

- Hermes speaks the Hermes-KMS UAPI v13 surface. A v11 driver is still the
  floor and behaves exactly as before; a newer one lights up three things.
  Session bindings are revoked before the output is disabled, so a capture
  worker blocked in `WAIT_FRAME` is cut loose at once with `EACCES` instead of
  finding out at its next timeout, and a bind already in flight with the token
  Hermes is about to forget can no longer land in between. The diagnostics
  endpoint gained the session's binding counters - `bound_fds`, `binds`,
  `binds_rejected`, `unbinds`, `bindings_revoked` and
  `cross_session_buffer_exports` - which is how a leaked capability becomes
  visible: one capture worker plus the descriptor that reads the counters is
  two bound fds, and anything beyond that was handed out by someone else. And a
  driver that creates cards at runtime through configfs no longer reshuffles
  the pool between two enumerations, because `device_index` is neither dense
  nor stable there; session cards are ordered by the session index their
  private seat and broker are named after, which is stable by construction.
- A virtual output the driver refuses to enable now says what the driver would
  have accepted. `GET_CAPS` carries the mode envelope, which is compiled in on
  older drivers and configurable from UAPI v13 - an administrator can raise the
  maximum to 8K or lower it under what a client asks for - so the failure log
  names the requested mode and the range around it instead of leaving `EINVAL`
  to be guessed at.
- A virtual display no longer has to come from a pool sized before anyone
  connected. Hermes-KMS gained runtime card creation through configfs, which is
  root's, so Hermes ships `hermes-kms-card-broker`: a socket-activated root
  service that creates a card on a private DRM seat when asked and removes it
  when the display goes away. With it installed, an exhausted session pool is
  answered with a new card instead of a refusal; without it, nothing changes.
  Authorization is the peer's uid from `SO_PEERCRED` against
  `/etc/hermes/card-broker.allow`, which only root can write - not the socket's
  mode, because the uid is also what the card's `access_uid` is set from, and
  that is what gives the render node to that user and no one else. The broker
  allocates the session index rather than accepting one, since the driver's
  udev rules turn that index into the seat and the seatd instance that owns it,
  and two cards sharing an index would share a seat. A card can only be removed
  by the uid that created it, cards left behind by a Hermes that died are swept
  at the next start, and one user may hold four at a time.
- Virtual displays now work on Hyprland, through Hyprland's own headless output
  rather than a virtual DRM device. Hermes asks the compositor to create one over
  its control socket, and Hyprland renders it on the primary GPU - so aquamarine
  never has to drive a display-only device, which is the thing it cannot do and
  the reason Hermes-KMS and EVDI both produce a black or frozen stream there.
  Everything after creation is the path wlr sessions already took: the client's
  mode is applied with `set_custom_mode` over `zwlr_output_manager_v1`, capture
  runs over `wlr-screencopy`, and the output is removed when the session ends so
  no stray monitor is left on the desktop. Hyprland sessions take this path
  whichever virtual-display backend is configured, because neither device backend
  can work there. It does require Hermes to run inside the session: the control
  socket is found through `HYPRLAND_INSTANCE_SIGNATURE`, and a service that
  cannot see it reports the feature as unavailable with the fix rather than
  failing at stream time.
- Hermes now probes what the running session can actually do and says so at
  startup, per feature, with the fix for anything it cannot. The classification
  answers *which* compositor; this answers *what it supports*, and the two are
  not the same question: COSMIC drives an output but cannot capture one, Hyprland
  speaks every protocol involved and still cannot keep content on a virtual
  display. The session's Wayland globals are read in a single registry roundtrip
  that binds nothing, so the probe is safe to run beside a live stream, and the
  rules that turn observations into advice are a pure function - every session
  shape Hermes has to advise is a test row rather than a machine somebody has to
  own.
- `readiness` distinguishes *degraded* and *unknown* from *unavailable*. "Works,
  but not as you asked" and "could not be determined" are different messages,
  and collapsing either into "unsupported" is how a fixable configuration gets
  read as a missing capability. A session with no window system attached now
  reports unknown for everything instead of inheriting X11's answers - that
  path previously told such a process every feature was ready.
- Hermes checks whether Hermes-KMS session cards carry a private DRM seat.
  Isolation has two halves installed separately: Hermes' own udev rules put a
  session's input devices on a private seat, and the driver's
  `70-hermes-kms-session-seats.rules` does the same for its DRM cards. With only
  the first in place a session starts, gets isolated input, and shares the host
  compositor's screen, because a card with no `ID_SEAT` is on seat0 where the
  host claims it. That was previously invisible: the seatd socket was validated
  and the seat assignment never was.
- Compositor classification now names the wlroots family and COSMIC instead of
  reporting them as unknown. sway, wayfire, river, labwc and niri take one
  strategy - plain `wlr-output-management`, no per-compositor workaround - so
  they are one class rather than one case each, and a new wlroots compositor
  needs no code beyond that list. The distinction matters because "unknown" has
  to keep meaning *Hermes cannot advise this session*: diagnostics previously
  could not tell a sway session, which is expected to work, from a desktop
  nobody has ever classified. `wlroots` is also matched as a family name, but
  only after every token has been read, because a desktop list is not ordered by
  specificity - Hyprland ships `Hyprland:wlroots`, and the reverse order must not
  turn the one compositor with a dedicated strategy into the generic family.
- A session that names no desktop is now classified from the control socket its
  compositor exports. `SWAYSOCK` and `WAYFIRE_SOCKET` join the existing
  `HYPRLAND_INSTANCE_SIGNATURE` fallback, because a compositor started from a TTY
  with `exec sway` leaves both `XDG_CURRENT_DESKTOP` and `XDG_SESSION_DESKTOP`
  empty - and that is precisely the setup a user reaching for virtual displays
  tends to have.
- The `output_layout_backend` reported by diagnostics names whichever compositor
  is driving `wlr-output-management`, not only Hyprland. The protocol is not a
  strategy, and a bug report that says COSMIC is a different report from one that
  says sway.
- Hermes now captures Hermes-KMS cursor-plane updates independently from primary
  frames and composites premultiplied ARGB cursors in both zero-copy and CPU-copy
  capture paths. The implementation validates fences, buffer layouts and update
  generations, handles hidden and edge-clipped cursors, and adopts the generic
  file-descriptor-scoped session-token contract. This path requires Hermes-KMS
  0.4.x with UAPI v11 and is intended for Hermes 0.6.0.
- Maintainer announcements on the Web UI home page. A known issue can now be
  published where the people hitting it will actually see it, instead of being
  rediscovered and reported once per user. Messages come from a `feed.json` on
  the repository's `feed` branch — deliberately off `main`, because a commit to
  `main` runs CI, force-moves the `nightly` tag and republishes the nightly
  release, which would announce a phantom new build to every installation. A
  message can target a version range, target only nightlies, expire on a date,
  and be dismissed; bumping its `revision` brings it back after an edit. The
  feed is untrusted input throughout: every field is validated, links must be
  absolute `http(s)`, and the text is rendered as text. `scripts/publish-feed.sh`
  edits and publishes it, validating first because the Web UI drops entries it
  cannot parse without saying so. Users can turn the whole thing off with the
  new `announcements` option, which also stops the outbound request.
- The compositor an isolated session runs is no longer weston by name in the
  source. `hermes_kms_session_compositor` selects a profile file - the command
  line, the environment it needs, and whether Hermes names its Wayland socket or
  discovers it afterwards - read from `~/.config/hermes/session-compositors/`
  before the profiles Hermes ships, so trying one out never needs root. Only the
  command line ever differed between compositors: the readiness wait polls the
  Hermes-KMS driver rather than the compositor, and one that names its own
  socket was already found by the code that handles gamescope. So a different
  compositor is a file, not a patch. `weston` is the profile Hermes ships and
  tests; a `labwc.conf.example` beside it documents the format and is supported
  by nobody.

  Two things are worth knowing before swapping one in. The readiness wait proves
  less than its name suggests - the driver reports the configured mode as soon
  as the output exists, so it clears before any frame is drawn, and a compositor
  that fails to start is caught by the process-exited check beside it rather
  than by the wait. And weston accepts KMS nodes only, for both its display and
  its rendering device (`--drm-device=renderD128` is refused with "is not a KMS
  device"), while the only KMS node backed by a real GPU belongs to seat0 -
  which a session on a private seat cannot open. An isolated session under
  weston therefore composites in software, on llvmpipe. A compositor that takes
  a render node separately does not inherit that limit, because a render node
  carries no seat assignment; the `{render_node}` placeholder exists for that.
- The host can see the isolated sessions running on it, and end one. There was
  no answer to "what is running on this machine": the client list is who may
  connect, and the streaming session list is who is connected, while an isolated
  session is neither - it outlives the stream that started it so a client can
  come back to the desktop it left, which is also how one comes to be running
  with nobody attached and no way to notice. `GET /api/sessions/list` reports
  each one with what is needed to tell them apart and to decide about them:
  whose it is, what it is running, the compositor and seat it is on, whether it
  runs as the Hermes user or as an account of its own, whether it is still
  alive, whether anyone is attached, and for how long it has been up.
  `POST /api/sessions/terminate` ends one by client uuid, stopping the stream
  first so the client is told the session ended rather than being left holding a
  stream into a desktop being torn down under it. Ending a session unpairs
  nothing and deletes nothing - the client may connect again and get the same
  session, with its files, back.

  The clients page grew a panel for this, refreshed on its own because a
  session's state and its uptime both move with nobody touching the page. It is
  hidden where the platform never runs one rather than showing an empty list
  forever, and ending a session asks first, since it takes somebody's desktop
  and anything unsaved in it.

- An isolated session no longer streams the host's audio to its client. Capture
  had one source for the whole machine, and the way the host's own sound reached
  a stream was by moving the host's default sink onto the sink being recorded -
  right for a session that is the host's desktop, and wrong for a session that
  is somebody else's. A client heard whatever was playing on the machine,
  including its owner's, and a second client would have taken that default away
  from the first.

  Each isolated session now gets a sink of its own, named after the session and
  made with the channel layout that client asked for at launch. Its applications
  are pointed at it when they start, capture records it by name, and the host's
  default sink is never touched - so what the client hears is its own session,
  what the host hears is the host, and neither is the other's. Sessions that
  share the host's desktop are untouched: with no session sink named, every
  decision in capture is the one it made before, down to which sink it selects
  and whether it moves the default.

  Two things had to be repaired to get there. A session's applications were not
  reaching an audio server at all: the session's `XDG_RUNTIME_DIR` is rewritten
  to a private directory, and that is also where a PulseAudio or PipeWire client
  looks for its server, so they were failing to connect rather than playing
  anywhere. The host's sockets are now named explicitly. And a session that has
  a Unix user of its own is deliberately left out of this for now - it gets an
  audio server of its own along with its user manager, one Hermes cannot reach
  through a `0700` runtime directory, so a sink made on the host's server would
  be one that session never plays into and capturing it would hand the client
  silence. That case still hears the host, and says so in the log.

- An isolated session now actually runs as its own Unix user, where before it
  was a session in name only. It had a seat, a card, a Wayland socket and input
  devices of its own, but it ran under the uid Hermes runs under - so it read
  and wrote the host user's home, keys and profiles, which is the isolation that
  matters. With the session broker installed, Hermes asks it for the client's
  account and starts the session under that uid; with no broker, nothing changes
  and the session runs as before. A broker that is installed but will not hand
  out an account fails the launch rather than falling back to the host user,
  because a silent fallback is the one outcome installing it was meant to
  prevent.

  The environment stops carrying the host's session with it. It is copied from
  the Hermes process, and a copy carries the address of the host's session bus:
  an application that registers as a unique instance found the host's copy of
  itself already on that bus and handed the window to it, which is why a
  terminal opened in an isolated session appeared on the host desktop while a
  browser opened in the session. That address is also how a session would reach
  the host's clipboard, notifications and wallet. It goes, along with the host's
  audio server, credentials and identity, and systemd supplies the session's own
  in their place.

  One runtime directory became two. The session's belongs to its uid and Hermes
  cannot write it; the generated compositor config stays in Hermes' own, which
  the session can only read. Two consequences follow. Hermes can no longer list
  the session's directory to find the Wayland socket the compositor made, so the
  broker lists it and returns the name - `SOCKET` - and a compositor's log now
  goes to the journal rather than to a file Hermes owns, under
  `journalctl -u hermes-session-N`. Whether the session is alive is a question
  for systemd too, since there is no child process left to ask: `STATUS` reports
  the unit's state, and a unit that is still starting counts as running rather
  than as one that already died.

  What runs inside the session - the desktop application, the detached commands
  - runs there as well, each as a unit bound to the session's with `PartOf`, so
  stopping the session still takes all of it down the way terminating the
  process group used to.

- An isolated session can be given a Unix account of its own.
  `hermes-session-broker` is a small root service, socket-activated like the
  card broker and authorized the same way - the peer's uid from `SO_PEERCRED`
  against a root-owned allow file - that maps a paired client to an account and
  creates it on first use. Separate uids are the only isolation on Linux the
  kernel actually enforces; everything softer is a convention a determined
  client walks around. Accounts are never removed implicitly, because a save
  game outliving an accidental unpair is worth more than a tidy passwd file,
  and `--max-sessions` bounds how many may exist - eight by default, matching
  the driver's seat pool.

  The account name is derived, never received: a client-supplied identifier is
  validated to hex and dashes, used only as a lookup key, and never reaches a
  path, an account name or a command line. No shell is involved anywhere in the
  broker. The account has no shell of its own, no sudo, and is in none of
  `wheel`, `video`, `input` or `render`; its GPU access comes from the
  Hermes-KMS card's per-card `access_uid`. Its home is `0700` under a root that
  is traversable but not listable, so one session cannot enumerate the others.

  It is in `hermes-session`, and the polkit rule shipped beside it refuses that
  group every action. That rule is not optional hardening: a session on a local
  seat counts as "active and local" to polkit, a category a stock desktop hands
  well over a hundred passwordless actions - powering the host off, mounting its
  disks, unlocking encrypted volumes. The broker refuses to create an account at
  all while the group is missing, so an account cannot come to exist on a
  machine where the rule is not yet in place.

  Provisioning is no longer all it does: `START` runs a session under that
  account and `STOP` ends it. Hermes runs as the person whose machine it
  streams, so it cannot become anybody - the broker can, and asks systemd for a
  transient unit with `User=` set to the session account rather than forking one
  itself. That distinction is the whole design. A process this broker forked
  would inherit the confinement the broker is under, which forbids a network,
  forbids writable-executable memory and hides `/home`; no desktop survives
  that, and a child cannot shed a namespace or a seccomp filter. A unit PID 1
  starts is confined by its own settings instead, gets a cgroup and a lifetime
  of its own, and is reaped by systemd - so a broker restart is not a dropped
  desktop. `systemd-run` is asked rather than the bus method called by hand, for
  the reason `useradd` is asked rather than `/etc/passwd` written.

  The session gets a runtime directory and a user manager - and so a session
  bus, a Wayland socket and a PipeWire socket - from lingering, which `START`
  enables and `STOP` turns back off, because otherwise every client that ever
  streamed would leave a manager running on the host for good. It does not get a
  logind session or a PAM stack, because its compositor takes its seat through
  seatd. `START` is the one request that carries more than a line: a command and
  an environment do not fit on one, and splitting them on whitespace is a
  quoting bug waiting to happen, so it is a block of `ARG` and `ENV` lines each
  used whole, ended by `END`. `XDG_RUNTIME_DIR` is set by the broker after the
  caller's environment, so it always matches the uid it belongs to.

  `scripts/session-broker-test.sh` exercises all of this against real accounts
  and real units in a disposable virtme-ng guest, because none of it can be
  faked: what is worth asserting - a home nobody else can read, a unit running
  under another uid, lingering that goes away again, a polkit rule that denies
  that uid and throws for nobody - only exists on a machine where it really
  happened.

  The map from client to account is the broker's only memory, so it is treated
  as the record it is. A line that does not parse fails the whole read instead
  of being skipped: skipping it is silent data loss with somebody's saves as the
  blast radius, because the next write persists the file without that line and
  the client it belonged to comes back, matches nothing, and is handed a fresh
  account while its old home sits unreferenced. Writes are fsynced before the
  rename and the directory after it, so a crash cannot leave a map that is
  present, empty and authoritative. `PURGE` removes the account first and the
  mapping second - the other order loses a slot for good when `userdel` fails,
  because the account survives with nothing pointing at it and the slot search
  skips every name already in passwd - and `ENSURE` recreates an account the map
  claims but passwd does not, so neither half of an interrupted purge strands a
  client.

- Issue forms under `.github/ISSUE_TEMPLATE`, because the reports arriving
  without a log or a system description cannot be acted on and the blank issue
  box asked for neither. There is one form per kind of failure, and each asks
  only for what that kind actually needs: a bug report and a virtual-display
  report differ by the compositor's own output list, a crash report by
  `coredumpctl`, a build failure by the command and its full output.

  What every form shares is a single copy-paste shell block that prints the host
  in one go - Hermes version and commit, distribution and kernel, desktop and
  session type, GPU and driver, the Hermes/EVDI/Mesa package versions,
  `dkms status`, the loaded modules, every `hermes_kms` module parameter, the
  permissions on `/dev/dri`, the user's groups, and whether the service is
  enabled and running. Those are the answers that were missing one at a time
  across the reports so far, and asking for them one at a time is what turned
  each into a conversation. The log section names all three places a log can be
  taken from - the Web UI's Troubleshooting page has a copy button, the file is
  `~/.config/hermes/hermes.log`, and `journalctl --user -u hermes` has it too -
  says to raise the level to `debug` and reproduce first, and says what a log
  contains so it can be redacted rather than withheld.

  Blank issues are turned off, so the forms are the way in, and the chooser
  links out to the compatibility document, the troubleshooting guide, and the
  Hermes-KMS and Hestia trackers for problems that belong to them.

### Changed
- Explain that explicit per-app Mirror/Extend layouts override global exclusive mode, and that overlapping differently sized outputs can crop the desktop.
- NVIDIA sessions on a Hermes-KMS display upload each captured frame by DMA
  from page-locked memory. The CPU copy used to land in pageable memory, which
  the CUDA driver copies a second time into a staging buffer of its own before
  a transfer that stays below PCIe speed. The frames are allocated in the
  primary context FFmpeg's NVENC uses, and given FFmpeg's context flags first
  so the encoder can still open it.
- NVIDIA capture of a Hermes-KMS display copies each frame in about a quarter
  of the time. The CPU-copy path mapped the whole scanout buffer again for
  every frame, and the driver maps that memory in one 4 KiB page per fault: at
  1440p that was 3,600 faults and about 5 of the 6.5 ms the capture took, and
  at 4K it was 21 ms, longer than a 60 fps frame lasts. Scanout buffers are now
  mapped once and reused while the compositor rotates through them, and a
  whole-frame copy is split into 2 MiB blocks, because a single copy of a 4K
  frame fell onto glibc's large-copy strategy, which reads these mappings at a
  third of the speed. On a Ryzen 7 5700X the capture now takes 1.5 ms at 1440p
  and 3 ms at 4K. The frame is also timestamped when it becomes ready instead
  of after the copy, so the processing latency reported to the client includes
  the capture step it used to leave out.
- The documentation says Hermes where it meant Hermes. Most of `docs/` came
  across from upstream unedited, and the parts a new user reads first were
  telling them to install and run a different program: Getting Started's whole
  install section fetched LizardByte's Sunshine — the AppImage, the Flatpak, the
  copr repository, `pacman -S sunshine` — and never mentioned the packages this
  project actually publishes; Troubleshooting's first entry, resetting a
  forgotten Web UI password, ran `sunshine --creds`; Building cloned
  `ClassicOldSong/Apollo`. The install, setup and usage sections now describe
  the real artifacts (one `.deb` per supported Ubuntu LTS, one `.rpm` per
  supported Fedora, the Arch package, and the rolling nightly), the real binary
  and unit names, and say plainly that no AppImage, Flatpak, Homebrew, macOS or
  Windows package is published — a third-party *sunshine* package is a different
  program, not a repackaged Hermes.

  The inherited pages that describe upstream's infrastructure now say so instead
  of implying it is ours: the changelog page embedded Sunshine's changelog and
  now carries this one, Docker pointed at `lizardbyte/sunshine` images and now
  explains the difference between `docker/` (build images) and
  `packaging/container` (the runnable one), Third-Party Packages listed
  Chocolatey/Scoop/nixpkgs/Solus builds of Sunshine, and Contributing described
  a CrowdIn integration, a clang-format lint job and a Codecov gate that do not
  exist in this fork — it now documents the two suites CI does run, and how to
  run both locally.

- The API reference matches the server again. It documented 19 of the 40 routes
  and one that no longer exists (`DELETE /api/apps/{index}`, replaced by
  `POST /api/apps/delete`), and said every call authenticates with the admin
  password. The Hestia v1 surface, the metrics endpoint, the login and OTP
  routes, the EVDI and Hermes-KMS driver status endpoints and the clipboard
  routes are now listed, each with the authentication it actually requires: the
  Web UI routes take the admin account, `/api/hestia/v1/*` takes the paired
  client certificate plus a per-client permission, and `capabilities` takes
  nothing at all, deliberately, so a client can detect Hermes before pairing.

- `server_cmd` is documented. It has been configurable in the Web UI and
  advertised to clients holding the `server_cmd` permission for as long as the
  fork has existed, while being the one setting absent from the configuration
  reference — including the part worth knowing before enabling it, that the
  command runs with the Hermes process's privileges at a remote client's
  request.

- The compatibility record is part of the documentation site. It is the document
  the README and the issue forms point people at, and it was the one page
  Doxygen never built, because it was missing from the input list. The site also
  called itself Sunshine and loaded a logo from two files that do not exist in
  this repository.

- The Web UI has tests. It had none of any kind, which is how a computed
  feeding the root render came to blank the whole home page over one field of
  the wrong type: `hostWarnings` lived inline in `index.html`, where nothing
  could reach it without a browser. It is now a module, and the banners it
  produces are checked - including that a malformed field costs one banner
  rather than the page. `npm test` runs them, and so does CI.

- CI now runs the test suite against a real compositor. The hard part of this
  project is what a compositor does with the outputs Hermes asks it for, and no
  test could see one: every Wayland case skipped itself on a runner with
  nothing on `WAYLAND_DISPLAY`, so the layout arithmetic behind two reported
  bugs was checked only against numbers written down by hand. The `test` job
  now brings up a headless sway - the wlroots headless backend needs no GPU and
  no seat - laid out the way the reports described, a 4K output at scale 1.6
  beside a 1080p one, and runs the Wayland suites against it in a second pass
  over the same binary. The pass fails if those tests skip, so a fixture that
  quietly stops being applied turns the job red instead of leaving it green and
  covering nothing.

  Software rendering means no linux-dmabuf, so the dmabuf capture cases still
  skip; this covers the geometry, which is where the bugs were.

- The container image no longer needs `SYS_ADMIN` to stream the desktop. The
  image sets file capabilities on `sway` and `hermes` for Steam's
  pressure-vessel sandbox, and the effective bit on `sway` is not advisory:
  `execve()` of a file whose permitted set holds a capability the process cannot
  receive fails with `EPERM`, so under rootless Podman sway did not lose a
  privilege, it did not start - and Hermes came up on a host that looked like it
  had no display at all. The entrypoint now drops those file capabilities when
  the bounding set has no `SYS_ADMIN` to give. Steam still needs the grant, and
  the README no longer claims otherwise ([#29]).
- The container entrypoint writes the detected encode GPU to `adapter_name`, so
  capture and VAAPI both use it. Both fallbacks were wrong on a hybrid host:
  VAAPI assumed `/dev/dri/renderD128` and capture took the first node that
  opened ([#29]).
- The container image's base is fully qualified (`docker.io/cachyos/cachyos`).
  Podman enforces short-name resolution and a non-interactive build cannot
  prompt for a registry, so an unqualified name simply failed to build there
  ([#29]).
- `packaging/container/README.md` documents the Podman and Quadlet path, rootless
  host device permissions (including the `uhid` module and `uaccess` rule that
  DualSense support needs), hybrid-GPU node selection, and why the headless
  deployment raises no virtual-display warning ([#29]).
- A nightly build now carries the commit it was built from in its own version:
  `0.5.1+abc1234` rather than a bare `0.5.1` indistinguishable from the release.
  The boot log, `/api/config` and the home page all show it, so a report from a
  nightly identifies its exact source. `+` is SemVer build metadata, so it sorts
  equal to the plain version rather than below it — a nightly is 0.5.1 plus
  commits, not a 0.5.1 pre-release — and it is the one separator Arch `pkgver`,
  `dpkg` and `rpm` all accept, so the package filename, the package manager's
  version and the version the binary reports stay in agreement. A stable release
  built from a `v*` tag is unchanged and still ships the bare number.
- The compatibility record no longer treats RDNA3/Navi 3x as a suspect in the
  GNOME black-stream report. The same import succeeded from plain `udmabuf` on
  the affected RX 7800 XT, the actual Hermes-KMS imported-scanout re-export bug
  is fixed in 0.3.2, and the reporter confirmed video; the RDNA3-specific tester
  request is therefore retired ([#23]).

### Fixed
- Preserve the existing shader directory symlink when reconfiguring instead of recreating it and risking deletion of source shaders.
- Treat capture=kwin as KMS when using Hermes-KMS and report actionable capture initialization errors instead of misleading encoder failures.
- Exclusive mode is no longer documented as impossible on GNOME. It was
  implemented through Mutter's `ApplyMonitorsConfig` in this same unreleased
  cycle, and the configuration reference still said Mutter exposes no interface
  Hermes can drive and that the physical outputs stay on — the one place a user
  checks before trying it.

- The KMS capture failure message told the user to run `setcap` on
  `$(which sunshine)`, a binary no Hermes package installs, and then referred
  them to upstream's AppImage and Flatpak instructions for packages this project
  does not publish. It now names `hermes`, says the packages already apply the
  capability in their post-install script, and points at this repository's
  troubleshooting guide. The Web UI's "see more" link under the application list
  pointed at Sunshine's app-examples page rather than the one in this
  repository, which is the one that documents `virtual-display-layout`.

- `getMetrics` had been inserted between `getApps`'s documentation block and
  `getApps` itself, so Doxygen attributed "Get the list of available
  applications" and the `/api/apps` example to the metrics handler and left
  `getApps` undocumented — which is why the API page's `GET /api/apps` entry
  rendered empty. `GET /api/config` rendered empty for the same reason.

- The `.deb` and `.rpm` jobs marked `/__w/Apollo-Linux/Apollo-Linux` as a git
  safe directory, a path that stopped existing when the repository was renamed,
  so the step did nothing. They now use `${GITHUB_WORKSPACE}`, as the other two
  jobs already did.

- NVENC works on pre-Turing NVIDIA cards again, in every Linux package. Hermes
  compiles its own RGBA-to-NV12 kernel, so the toolkit that builds a package
  decides which cards that package can encode on — and CUDA 13 dropped code
  generation for every compute capability below 7.5. A GTX 1060 captured fine,
  opened the encoder fine, and then died on the first frame with
  `cudaErrorNoKernelImageForDevice`; with VA-API unavailable on the proprietary
  driver and software encoding refused for Hermes-KMS capture, that left the
  card with no working encoder at all. Maxwell, Pascal and Volta were all
  affected.

  Every package now builds against CUDA 12.9, the last toolkit that still emits
  those architectures, so all five cover the same range: compute 5.0 through
  12.1, Maxwell to Blackwell. The only target lost is `sm_110`, a datacenter
  part. This also closes a gap in the other direction — the Ubuntu 24.04 package
  was on CUDA 12.6, which predates `sm_120`, so it had never supported the
  RTX 50 series.

  The toolkit no longer comes from the distributions, which is what made this
  unfixable a release at a time: NVIDIA publishes 12.x for neither Fedora 43/44
  nor Ubuntu 26.04, and Arch has moved to 13.x.
  `scripts/install_cuda_redist.sh` fetches nvcc, the runtime and the CCCL
  headers from NVIDIA's redistributable archives — about 84 MB against the 4 GB
  of the runfile installer — and corrects `crt/math_functions.h` for the C23
  math functions glibc 2.41 declares `noexcept`, which nvcc otherwise rejects.

  nvcc 12.9 refuses any host compiler newer than GCC 14, and all four releases
  now ship something newer, so `scripts/install_cuda_host_gcc.sh` finds one for
  nvcc alone: from the distribution where it is still packaged, from the last
  Fedora release that carried it where it is not, and from the Arch archive —
  unpacked under a prefix, not installed — for Arch, which keeps no compat
  compilers at all. Only `src/platform/linux/cuda.cu` goes through nvcc, at
  C++17 against a handful of standard headers, so every other translation unit
  stays on the compiler its release ships ([#43]).

- The `.deb` no longer declares dependencies that do not describe it. The
  package's `Depends` was a hand-written list, and it was wrong in both
  directions: it pulled in `libboost-all-dev`, a build-time `-dev` metapackage
  worth hundreds of megabytes that nothing needs at runtime, because Boost is
  linked statically here - and it named neither ICU nor miniupnpc, which the
  binary genuinely does load. Several other entries only resolved through
  virtual-package provides left over from Ubuntu's time_t transition
  (`libssl3` is now `libssl3t64`, `libcurl4` is `libcurl4t64`).

  The list is now generated with `dpkg-shlibdeps` from what the binary actually
  links, the way a normal Debian build does it. An omission was the dangerous
  half of the old list: apt installed the package without complaint and the
  binary then failed to start on a release whose sonames had moved, which is
  much harder to diagnose than a refused install.

- The `.deb` is built for each supported Ubuntu LTS rather than only 24.04, for
  the same reason as the Fedora packages: 24.04 carries `libicu74` and
  `libminiupnpc17`, and 26.04 carries `libicu78` and `libminiupnpc21`. Each
  package names its release in the filename, for example
  `hermes_<version>_ubuntu26.04_amd64.deb`. The builds now run in plain
  `ubuntu:<release>` containers instead of on the CI runner image, so a package
  can only depend on what that release actually ships; a runner image carries a
  great deal of extra software, and anything the build happened to link from it
  would have become a dependency that real users do not have.

- The `.rpm` installs on a current Fedora again. CI built one package, on Fedora
  40, and an RPM carries as its dependencies the exact library sonames it linked
  against at build time - so the package demanded `libicuuc.so.74` and
  `libminiupnpc.so.17` from every machine it landed on, and dnf refused it on
  every Fedora that has moved past those. Fedora 40 went end of life in May 2025,
  so that was all of them.

  Packages are now built once per supported Fedora release, currently 43 and 44,
  and each is stamped with the release it was built on: install
  `hermes-<version>-1.fc44.x86_64.rpm` on Fedora 44. The set of releases is a
  matrix in the build workflow, so keeping up with Fedora is a row to add and a
  row to drop rather than a rewrite.

  Each release builds against the CUDA toolkit from its own NVIDIA repo, which
  for both is CUDA 13. CUDA 13 dropped code generation for compute capabilities
  below 7.5, so the NVENC paths that go through CUDA cover Turing and newer in
  these packages; pre-Turing NVIDIA cards fall back to VA-API, as they already
  did in the Arch package. NVIDIA publishes no 12.x toolkit for these releases.

- A session that uses the virtual display exclusively no longer leaves the host
  on the wrong speakers. Blanking the physical monitors takes their audio
  devices with them - a sink that belongs to an HDMI or DisplayPort output goes
  away with the output - and the sound server hands the default to whatever is
  still there, a network receiver in the reported case. Hermes read the host's
  default sink well after that had happened, so what it recorded as "the sink to
  put back" was already the substitute, and it dutifully restored the substitute
  when the stream ended. It also issued that restore before the monitors were
  back, so even the right name would have named a sink that did not exist yet.

  The default is now read before the monitors are allowed to go dark, and the
  restore waits for that sink to reappear - up to ten seconds, cancelled early
  if another session starts - instead of firing into the gap. The wait is
  bounded that tightly because the host's default is still the stream's virtual
  sink until it ends: a device that never comes back, such as a headset
  unplugged during the session, costs that much quiet and then leaves the
  choice of default to the sound server. A session
  that starts while a previous one's restore is still waiting keeps the
  already-recorded default rather than reading a new one. `is_sink_available()`
  on Linux, which the wait is built on, was a stub that always answered yes; it
  now asks PulseAudio. Exclusive mode requested per app, through the app's
  virtual-display-layout rather than the global setting, also gives the monitors
  back at the end of the session - it previously only did so when the global
  setting happened to be on as well ([#41]).

- The home page no longer goes blank when a field of the config response has
  the wrong type. `hostWarnings` feeds the root render with no error boundary,
  so a value it could not cope with left it undefined, the render dereferenced
  `.length`, and `v-cloak` hid the torn-down tree - an entirely blank page
  rather than a partial one, which reads as a server or auth failure. It no
  longer trusts the shape of what it is given: a bad field costs its own banner
  and nothing else ([#40]).

- A `hermes.conf` key no longer replaces the field of the same name in the Web
  UI's config response. `saveConfig()` persists whatever the config page posts
  back and the page posts the whole response, so a read-only field such as
  `streamPorts` really does end up in the file - and the merge then overwrote
  the JSON array with the string the config parser produces. `"[]"` is truthy,
  so the home page's `|| []` guard did not fire, `.filter` was not a function,
  and the computed feeding the root render threw: `v-cloak` left the whole page
  blank rather than partly drawn, which made it look like a server or auth
  failure. Every other page was fine, because only the home page reads that
  field. The response is now authoritative for what it computes, and the keys
  it computes live in one list that both the config parser and the response
  consult, so the two cannot drift apart again ([#40]).

  The served Hestia capabilities document is also checked against the
  `capabilities.schema.json` this repository ships, which is the contract that
  had silently drifted in [#36]; a schema keyword the check does not implement
  fails rather than passing quietly.

- The virtual display no longer lands on top of the physical monitor under KDE.
  KWin keeps a saved setup per output combination and replays it when a
  connector appears, so a combination last used by an exclusive session came
  back with the monitor disabled and the virtual connector at the origin.
  Hermes placed the virtual output by scanning the outputs that were enabled at
  that moment, found none, and left it at 0,0 - then re-enabled the monitor in
  the same transaction, which put it back at 0,0 as well. Both sat at the
  origin, KWin composed the same desktop region onto both, and the client
  received the host's screen cropped to the resolution it had asked for, with
  absolute input mapped against the same wrong geometry.

  The placement now reads the layout the session is about to restore - the
  snapshot taken before the hotplug - rather than the transient state KWin is
  replaying, and consults the live layout only to drop outputs that have since
  been unplugged. The outputs being restored are also given their previous
  positions in the same transaction instead of only being enabled, so KWin no
  longer keeps the position from the setup it replayed. Affects every KWin
  virtual display, Hermes-KMS and EVDI alike.

- A second client resuming a running app now gets its own resolution. `/resume`
  only configured the display when there was no virtual display, so an app that
  still owned one kept the mode the previous client negotiated: A streams at
  1440p and disconnects, B resumes the same app at 1080p and gets A's mode. The
  missing branch applies the new client's geometry before the encoders are
  probed, on a shorter deadline than a launch uses because it runs inside the
  HTTP handler a client is waiting on. Where the compositor keeps its own mode
  anyway, that is now reported rather than swallowed - `changeDisplaySettings()`
  returns 1 for it, and the launch paths say so too. Capture reads the real
  scanout geometry either way, so the stream follows the display rather than the
  request. Ported from [#18] by @teodorgross.

- A host with no routable IPv6 address can stream again. The streaming control
  server asks enet to bind the wildcard address, and enet resolves that through
  `getaddrinfo` with `AI_ADDRCONFIG` - which refuses to return `::` unless the
  machine has an IPv6 address on something other than loopback. It reports that
  through a return value nobody read, so the address stayed as it was found and
  the bind went out with a length of zero. Every session failed, on a host where
  binding the wildcard would have worked perfectly; the wildcard was never the
  problem, resolving its name was. It is built directly now, which is what a
  wildcard deserves anyway - there is nothing in it to resolve ([#33]).

- The address family setting could not actually be changed from the Web UI. The
  page drops any value equal to the default it declares, and its declared
  default for `address_family` still said `ipv4` after the server's became
  `both` in 0.5.0. So the page showed "IPv4 only" on a host running dual-stack,
  and choosing "IPv4 only" wrote nothing and changed nothing. The two defaults
  agree again.

- Wayland screencopy capture on a multi-GPU host allocates its buffers on the
  GPU the compositor renders with, learned from linux-dmabuf default feedback,
  before consulting `WLR_RENDER_DRM_DEVICE` or scanning render nodes. The scan
  keeps the first node that can allocate a buffer, and on an Intel + NVIDIA
  desktop with Hyprland on the NVIDIA card that is the Intel iGPU: its buffer
  allocates fine and Hyprland then refuses to import it with a fatal protocol
  error. That error was invisible, because the Wayland connection was never
  checked for one; every frame looked like a timeout and the client got a black
  stream with working audio and input. A dead connection is now logged once,
  ends capture on a protocol error, and reinitialises it on any other loss.
  `adapter_name` still wins when set, with a warning if it names another GPU
  ([#34], [#29]).
- A session no longer crashes the server when the control port cannot be bound.
  `net::host_create` set a socket option on the result of `enet_host_create`
  before checking it, and enet returns null whenever it cannot create or bind
  the socket - the port already being taken being the ordinary way that
  happens. So a bind failure at session start was a SIGSEGV instead of the
  "Couldn't bind Control server to port" its caller is written to report, and
  the server died every time a client connected. The failure is now logged with
  the address, the port and the address family, which is what tells the two
  causes apart. Present since the QoS tagging landed upstream in early 2024, so
  it is not specific to Hermes ([#33]).

  A log line is not an answer for someone holding a controller, though, so the
  reason now reaches them two other ways. A stream that cannot start raises a
  desktop notification naming the port, the same way a failed app launch
  already does. And because the streaming ports are only bound once a session
  starts, a port another program has taken stays invisible until someone tries
  to play - so the home page now probes them while nothing is at stake and says
  which one is taken, next to the other host warnings. The probe is skipped
  while a session is live, since Hermes holds those ports itself then and every
  one of them would read as taken.

- The Hestia capabilities document advertises only the virtual display backends
  a client can be served by (`evdi`, `hermes_kms`), which is also what
  `capabilities.schema.json` allows. Advertising `none` made every shipped
  Hestia reject the whole document and launch without asking for a virtual
  display, so the physical monitor was mirrored instead ([#36], [#25]).
- Absolute pointer input now lands on the streamed display under GNOME. Mutter
  measures an absolute pointing device against the extents of the whole stage,
  so a client's coordinates only arrive on the right monitor once they carry
  that output's offset within the desktop envelope. Hermes resolved that
  geometry through kscreen-doctor alone, which no GNOME session answers, and
  only asked for it when `hermes_kms_multi_output` was on — a flag that is off
  by default and unrelated to the question. On GNOME, where the physical outputs
  cannot be turned off for the session, that left every stream measuring the
  client's screen against the virtual output alone while the pointer moved over
  a desktop several times wider: the reporter's 1600x1068 tablet stretched
  across a 4160-wide desktop, putting its left-hand 61% on the physical monitor.
  Geometry now comes from `org.gnome.Mutter.DisplayConfig` on GNOME, is asked
  for on every shared desktop rather than only in multi-output mode, and is
  resolved for the CPU-copy capture path as well, which never asked at all
  ([#22]).

  It is read from the logical monitor layout, which is the space the pointer is
  measured in - so a scaled monitor counts as mode divided by scale and a
  rotated one has its axes swapped - and returned in the streamed output's own
  pixels, so coordinates that arrive in the captured mode's pixels need no
  conversion.

- A virtual output added to a scaled GNOME desktop is no longer placed past the
  edge of the layout. The right edge it is butted against was computed from the
  monitor's mode rather than from the layout rectangle, so at 200% the new
  output was pushed twice as far right as it should be, leaving a gap - and
  Mutter refuses a layout whose logical monitors are not all adjacent, so the
  whole configuration was rejected rather than just the placement. Where the
  backend demands a single scale for the desktop, the new output now adopts it
  instead of asking for one of its own, which is refused for the same
  all-or-nothing reason.

- Absolute input on wlroots compositors is mapped in the compositor's logical
  coordinate space. Hyprland and sway spread an absolute device across the
  logical bounding box of all outputs, in scaled pixels and including a
  negative origin; the envelope Hermes normalised against mixed each output's
  logical position with its physical mode size and assumed the layout started
  at 0,0. On a scaled desktop with a physical monitor and a virtual display
  both active the cursor therefore reached a different area of the streamed
  output than the client pointed at, and only turning the physical monitor off
  made it line up. The envelope is now built from the logical sizes xdg_output
  reports and, like the GNOME geometry above, expressed in the streamed
  output's own pixels, so mouse, touch and pen share one mapping.

  The Hyprland virtual output is placed at the logical right edge of the
  layout instead of past it: the edge was logical x plus mode width, which left
  a gap after a monitor at any scale other than 1. The output also keeps its
  mode and scale across a hotplug through a monitor rule of its own. The
  wlr-output-management state Hermes applies lives in its client connection and
  is erased when that connection closes, so the next rule reload put the
  headless output back on the catch-all rule and rescaled it mid-stream
  ([#35]).

- Five defects in the ext-image-copy-capture backend, found by reviewing it
  after it landed rather than before. The worst one disarmed the protection the
  backend was written around: `icc_capture()` overwrote the reinit that an
  allocation failure had just set, so a capture that could never produce a frame
  reported a timeout instead, the failure streak never advanced, and the stream
  stayed black forever - the exact outcome the streak counter exists to end. Two
  session-negotiation failures were not counted either, so a compositor offering
  only shared memory reinitialised without limit. A frame failed for an unknown
  reason leaked its buffer and one file descriptor per plane, at frame rate, and
  a multi-plane modifier buffer is the likeliest thing to be failed that way.
  Session constraints accumulated across renegotiations instead of replacing
  them, so a format the compositor had dropped could still be allocated. And a
  reinit raised while arming the first frame was lost to the dispatch loop.
- A compositor config written into a nested directory could be left
  untraversable by the session account: only the immediate parent was made
  readable, while `create_directories()` may have built a whole chain.
- "Always create Virtual Display" now says what it does not do, and the Steam
  Big Picture example says why it cannot help there at all. The option creates a
  display; where a window opens is the compositor's decision, and Hermes never
  asks it to put anything anywhere. The shipped `Steam Big Picture` entry is a
  sharper case still: `steam://open/bigpicture` is a URL handed to the Steam
  already running on the desktop, so it asks that process to change modes and
  starts nothing - the window cannot land on a display it was never launched on.
  The entry that does what people are reaching for is `Gamescope Steam
  Session`, which runs Steam inside a Gamescope compositor of its own at the
  client's resolution; it now ships with `virtual-display-layout: mirror` so
  the virtual display clones the desktop instead of sitting beside it empty,
  and existing installs are migrated to the same layout. Both entries are now
  documented, on the option and in the app examples. Reported in #31.
- Gamescope Steam Session no longer streams an empty virtual display. The
  v0.5.0 KScreen change that positioned the virtual output beside the physical
  monitors - instead of letting KWin clone it - left a nested Gamescope, a
  window of the desktop compositor placed on the primary monitor, off the
  captured output entirely. The launcher entry now uses the mirror layout, and
  the apps.json migration pins pre-existing launcher entries to it too.
- The Brazilian Portuguese strings for the independent-session option were
  overwritten with English in the previous commit; translated properly.
- A crash report is now something that can be answered. The Arch package
  suppressed its own `-debug` package and the workflow filtered it out of the
  upload, so the only binary anyone could install was stripped - and the two
  SIGSEGV reports received so far arrived as lists of raw offsets that nothing
  could resolve, not even with the exact release binary in hand. The shipped
  package is unchanged and still stripped; the symbols now exist beside it, so
  `coredumpctl gdb` on a reporter's machine produces a stack with names on it.
- A Hyprland session was told its virtual displays were unsupported by a
  backend it never needed. Everything on the Hyprland path was wired -
  `selected_backend()` returns `HYPRLAND_HEADLESS`, `createVirtualDisplay()`
  creates the headless output - except `openVDisplayDevice()`, which handled
  the `none` and Hermes-KMS backends and then fell through to EVDI. A host
  without libevdi installed therefore reported "EVDI is unavailable" and
  disabled virtual-display sessions, on a compositor whose headless outputs
  need no DRM device at all. It now recognises the backend, checks that
  Hyprland's control socket is reachable, and reports itself ready without
  touching EVDI. Contributed by @RZhyvitskyi in #32.
- Hermes never started in SteamOS/CachyOS Game Mode. The user unit was
  installed only into `xdg-desktop-autostart.target`, which KDE and GNOME
  activate and `gamescope-session` does not - so on a machine that boots
  straight into Game Mode the service was reported `enabled` and stayed
  `inactive (dead)`, with the user manager never mentioning it in the boot
  journal at all. It is now also wanted by `graphical-session.target`, which
  every session type reaches, Game Mode included. A `systemctl --user restart
  hermes` had always worked, which is what made this look like a startup-timing
  or environment problem rather than a unit that nothing was pulling in
  ([#2]).

  The `ExecStartPre` that ran `systemctl --user import-environment` goes with
  it. Run from inside the unit, that command copies variables out of its own
  environment - which systemd had already set to the user manager's - so it
  could only ever re-import what was present and never bring in the
  `DISPLAY`/`WAYLAND_DISPLAY`/`PULSE_SERVER` it was added for. It had been
  finding nothing since the day it landed, and said so in the journal.
- Per-session input tagging never reached udev, so isolated sessions were not
  actually isolated by input. Hermes names every virtual device it creates for
  a session with that session's tag, in `device_phys`, and the udev rules match
  on it to put one client's keyboard, mouse and gamepad on that client's seat.
  But inputtino only honoured `device_phys` on the uhid DualSense path: every
  uinput device it made ignored the field, because `phys` reaches the kernel
  only through `UI_SET_PHYS` on the uinput descriptor before `UI_DEV_CREATE`,
  and `LIBEVDEV_UINPUT_OPEN_MANAGED` leaves no window for that ioctl. Every
  session's devices therefore looked alike to udev, which had nothing to match
  on and left them all on seat0.

  The submodule now points at a fork carrying the fix, which opens
  `/dev/uinput` itself when a definition asks for a phys and closes it with the
  device. A definition with no phys keeps the managed path exactly as it was.
- Installing Hermes no longer breaks polkit for everyone on the host. The
  isolated-session deny rule declared its callback as
  `function(subject, action)`, but polkit calls rules as `(action, subject)` -
  so what the rule read as the subject was the action object, which has no
  `isInGroup`, and every authorization check on the machine died on the same
  `TypeError`. A rule that throws fails the check outright, which overrides even
  an action the policy grants unconditionally: the person actually sitting at
  the keyboard, in no Hermes session and in no `hermes-session` group, lost
  NetworkManager's `network-control` and got "Not authorized to control
  networking" when activating a connection. The rule had also never denied
  anything, because it threw before reaching the group test.
- Wayland capture no longer streams a black screen on a machine with two GPUs.
  The capture buffers handed to the compositor were allocated on the first render
  node that happened to open, and node numbers follow module load order - so on a
  hybrid laptop that is as likely as not the discrete card the compositor never
  renders on. Opening it succeeded; every frame after it failed with
  `DRM_IOCTL_MODE_CREATE_DUMB: Permission denied`, because Mesa had quietly
  fallen back to `kms_swrast` on a node no driver would claim. What reached the
  client was a stream with working audio, working input and no picture, while
  every encoder probe reported success - a probe encodes a synthetic frame and
  never touches capture. Hermes now takes the node from `adapter_name` if it is
  set, then from `WLR_RENDER_DRM_DEVICE` if the session named one, and otherwise
  scans every render node and keeps the first that can actually produce a buffer
  ([#29]).
- A Wayland capture path that cannot work now stops with the reason instead of
  retrying forever. Each failed frame ended the capture in `reinit`, which built
  a fresh capture object that considered itself the first to fail, so the same
  error repeated at frame rate for the whole session with no accumulating
  evidence anywhere - and since audio and input do not run through capture, the
  symptom was an interactive black screen rather than a failure. Buffer failures
  are now counted across reinits, the diagnosis is logged once instead of forty
  times a second, and a run of them ends the capture with what went wrong
  ([#29]).
- An unrecognized value in `hermes.conf` is no longer discarded in silence.
  Restricted keys kept their default and said nothing, so the config file stated
  one thing while every consumer behaved according to another - a typo, or a
  value written by a different version, was indistinguishable from never having
  set the key. The value, the key and the accepted alternatives are now logged.
- Hosts with no virtual-display device are no longer judged as broken EVDI hosts.
  `virtual_display_backend` accepts `none` (and reads the container image's
  `headless` as the same thing), and the readiness gates ask whether EVDI is
  selected rather than whether Hermes-KMS is not. A container install previously
  read as "EVDI backend, library missing, device unconfigured", which raised a
  home-page warning, offered an installer that could not run, and pointed at a
  `modprobe` that changes nothing there ([#29]).
- The EVDI installer is no longer offered where it cannot work. `/api/evdi/install`
  now refuses when EVDI is not the configured backend, and inside a container,
  where there is no polkit authority to ask and where a module installed in the
  container would match no kernel and drive no display ([#29]).
- The EVDI setup button rendered as the raw string `config.evdi_setup_button`.
  The key lived in the `apps` section of the locale files while the UI read it
  from `config`; the `apps` section's whole copy of the EVDI strings was dead and
  is gone ([#29]).
- The Wayland capture path no longer leaks a file descriptor per reinit.
  `gbm_create_device()` borrows the fd rather than adopting it, so destroying the
  device left it open - once per capture object, and a failing capture built a
  new one every frame.
- Configuring with CUDA enabled no longer reports "CUDA not found" on a machine
  that has the toolkit installed. Arch keeps nvcc in `/opt/cuda/bin` and puts it
  on `PATH` from `/etc/profile.d/cuda.sh`, which a build environment that is not
  a login shell never sources, so `check_language(CUDA)` searched `PATH` alone
  and missed a toolkit sitting right there. The configure step now also looks in
  `/opt/cuda`, `/usr/local/cuda`, their versioned siblings and `CUDA_HOME`, and
  for a toolkit that still rejects a GCC newer than it supports it picks the
  newest `g++-<major>` that toolkit accepts - then puts the same
  `check_language` check to the question again, so a toolkit that really is
  absent is still reported as absent. When the failure is genuine, the error now
  names the flags that aim the build at a toolkit and the log that records what
  the check tripped over ([#28]).
- nvcc no longer warns `incompatible redefinition for option 'std'` on every
  CUDA source. `CMAKE_CUDA_STANDARD` was set after `add_executable`, too late to
  initialise the target's `CUDA_STANDARD`, so CMake derived `-std=c++23` from
  `CXX_STANDARD` and the build then appended a literal `-std=c++17` of its own -
  two conflicting flags on one command line, with nvcc keeping the last. The
  default now precedes the target and the literal flag is gone, so the standard
  is stated exactly once. The CUDA sources still compile as C++17, which is what
  the trailing flag was already selecting; `-DCMAKE_CUDA_STANDARD=` still
  overrides it.
- The shaders directory is now copied whole when the build tree cannot symlink
  it. `file(CREATE_LINK ... COPY_ON_ERROR)` on a directory created an empty one
  under CMake 4.2 and below; 4.3 copies the contents and warns until a project
  says which behaviour it wants (`CMP0205`). Hermes asks for the contents, so a
  filesystem that refuses the symlink gets working shaders rather than an empty
  directory named after them.
- The session-seat remediation names the file `make install-udev` actually
  writes. The driver moved that rule from `70-` to
  `72-hermes-kms-session-seats.rules` so systemd's own `70-uaccess.rules`, which
  sorts after any `70-hermes-*` name, stops undoing its `TAG-="uaccess"` before
  the uaccess builtin runs. Anyone following the old message was looking for a
  file that is no longer installed.
- Every Hermes-KMS card past the first one is visible again. The primary card
  behind a render node was resolved with `drmGetDevice2()`, and libdrm tells two
  platform devices apart by their MODALIAS - which is `platform:hermes-kms` for
  all of them. `drmFoldDuplicatedDevices()` therefore folded the whole pool into
  one device and answered `-ENODEV` for every node but the first it happened to
  enumerate, so `hermes-kms.1` and up were dropped during enumeration with
  "Could not resolve the primary card". Isolated sessions found no session card
  to claim and fell back to the host card, and a card the broker had just
  created never appeared, failing after its three-second wait with a complaint
  about `92-hermes-kms-access.rules` that had nothing to do with it. The lookup
  now reads the character device's own `/sys/dev/char/<maj>:<min>/device/drm`,
  which names exactly one card and cannot confuse two devices for each other.
- Starting a Hermes-KMS session no longer logs the encoding GPU search as a
  string of errors. The search walks every render node on the machine and is
  meant to reject the Hermes one - it exports DMA-BUFs and does not encode - but
  said so at error level each time it did, three or four times per session,
  immediately before reporting the capture ready. A rejected candidate is now a
  debug line; an adapter named explicitly in `adapter_name` still fails loudly.
- Turning on isolated sessions no longer empties the Audio/Video settings page.
  Its warning names the per-device unit as `hermes-kms-seatd@N.service`, and
  vue-i18n reads a bare `@` in a message as the start of a linked translation
  key; `N.service` is not one, so compiling the message threw "Invalid linked
  format" the moment the alert first rendered and Vue tore the whole tab down,
  leaving the Save button alone on an empty page. The `@` is now escaped as the
  literal vue-i18n renders verbatim, so the unit name reads exactly as before.
  A sweep of the other 10,211 strings for the same class of breakage found one
  more: `apps.loading` in Portuguese had been mangled to `Carregandochar@@0`
  somewhere in the translation pipeline, which would have blanked the
  Applications page for anyone running that locale. It reads `Carregando...`
  again.
- An isolated session now actually starts its compositor. The weston and
  gamescope command lines were assembled with every interpolated value passed
  through a shell-quoting helper, but `run_command()` hands the string straight
  to boost::process, which splits on whitespace and never interprets shell
  syntax - so nothing ever stripped those quotes and weston was launched with
  `--log='/run/user/1000/hermes/sessions/hermes-s1/weston.log'`, apostrophes
  and all. It failed to open a path that does not exist, exited about six
  milliseconds in, and the control loop saw no process running and tore the
  session down before the client sent its first ping, which is why every
  attempt ended in `handshake_failed` followed by `Initial Ping Timeout`. The
  quoting is gone; the values interpolated there are generated identifiers and
  a path under `XDG_RUNTIME_DIR`, none of which carry whitespace.

## [0.5.1] - 2026-08-22

### Added
- Hermes now classifies the Wayland compositor it is running under instead of
  treating "wayland" as one case. KWin is configured through `kscreen-doctor`,
  Mutter only through `ApplyMonitorsConfig`, and Hyprland accepts the output
  through wlr-output-management and then cannot drive it — three
  strategies that differ in kind, previously selected by substring-matching
  `XDG_CURRENT_DESKTOP` twice in two backends, once case-sensitively. The
  classification reads the variable token by token, so a desktop that merely
  mentions another one's name is no longer handed its strategy, and a session
  that only exports `HYPRLAND_INSTANCE_SIGNATURE` is still recognised.
- A Hyprland session streaming a Hermes-KMS display now says, before the stream
  starts, that the backend is not supported there yet and roughly why: aquamarine
  wants every GPU owning an output to host its own GL renderer, which a
  display-only device cannot provide, and the builds that do import directly
  stall on the page-flip handshake against the driver's software vblank. The
  output is still activated — the warning is a diagnosis, not a refusal.

### Fixed
- Streaming a Hermes-KMS virtual display on KDE no longer ignores the resolution
  the client asked for. Every layer below the compositor held the negotiated
  geometry — the client requested 854x480, the virtual display was created at
  854x480, and the driver synthesised that exact CVT mode and marked it
  `DRM_MODE_TYPE_PREFERRED` — but the `kscreen-doctor` invocation only enabled,
  prioritised and positioned the connector and never named a mode, so KWin took
  1920x1080 from the standard ladder the driver also advertises. Because the
  capture path reports the real scanout rather than the requested geometry, the
  client received a full-resolution stream of a display it had asked to be
  small, with nothing in the log disagreeing. The layout command now carries the
  requested mode, and retries without one — warning that the stream will not
  match — if KWin refuses it. The same omission silenced mid-session mode
  changes: `changeDisplaySettings()` returned early whenever the requested mode
  already matched what creation had recorded, which is the ordinary case, so
  neither `hermes_kms::set_output()` nor the compositor was ever told. That
  shortcut now applies only to EVDI, whose costly reconnect it was written to
  avoid.
- Applying a mode to the compositor is now one path shared by every backend
  rather than two that had drifted apart. A mid-session resolution change told
  KWin and nothing else; GNOME was covered only because `process.cpp` happens to
  call `activateVirtualDisplayOutput()` immediately afterwards, and a wlroots
  session was not covered at all. The dispatch also cannot be called with
  `vdisplay_mutex` held — resolving the connector takes that same non-recursive
  mutex — so the lock is now released first and the constraint is stated where
  the next caller will read it.
- KWin is no longer asked for a mode blind. Hermes reads `kscreen-doctor -j`
  first and confirms afterwards, which separates the three failures that used to
  arrive as one `Layout command failed`: the output is not enumerated, it does
  not advertise the geometry, or KWin accepted the request and did not keep it.
  Refresh rates are compared rounded to whole Hz, the way `kscreen-doctor`
  itself matches a `WxH@R` argument, so a connector advertising 89.991 Hz is
  driven by asking for 90 instead of being reported as not advertising it.
- Mutter is likewise confirmed rather than trusted: `ApplyMonitorsConfig`
  returning cleanly is not the same as Mutter scanning out the mode, and an
  unconfirmed mode reaches the client as the resolution mismatch that renders as
  a broken image. Hermes now polls the state back for a second and says plainly
  when something else rewrote the layout.
- Output names reaching `kscreen-doctor` as words of a shell command are checked
  where the command is built, not only where the names were read. A name that
  fails the check costs that output rather than the session, except for the
  virtual output itself, whose layout is refused outright.
- `/api/virtual-display/status` reported `desktop.kscreen_available: false` on
  every KDE session: it compared the backend label against `"kscreen"` while the
  label has been `"kscreen-doctor"`. The generic wlroots label also now names the
  compositor behind it, so a report saying Hyprland is distinguishable from one
  saying sway.
- A session that falls back to the physical display now says why. Selecting a
  virtual-display backend is not the same as asking for a virtual display:
  `virtual_display_backend` and `hermes_kms_multi_output` choose which backend
  serves a request, while the request itself comes from the client
  (`virtualDisplay=1`), the client's certificate, the app's own setting, or
  headless mode. When none of those apply the virtual-display path was skipped
  silently, so a host whose Hermes-KMS panel read "ready" would stream the
  physical monitor at the wrong resolution with nothing in the log to explain
  it — reported independently twice ([#25]).
- Streaming a Hermes-KMS virtual display on GNOME no longer sends the client a
  black image. Hermes checked whether Mutter had adopted the virtual connector
  with a single D-Bus call issued immediately after connecting it — 6 ms in the
  reported case — so the connector was reliably still absent and the session was
  declared failed. Mutter does adopt it, but asynchronously, and at whichever
  mode it prefers rather than the one the client asked for: it drove the output
  at 1920x1080@60 while Hermes captured and encoded the requested 1600x1068@90,
  so the encoder published frames the compositor never rendered. Hermes now
  waits for Mutter to probe the connector and pushes the requested mode through
  `ApplyMonitorsConfig` instead of hoping the compositor picked it, appending a
  logical monitor at the layout's right edge when Mutter adopted the connector
  without placing it. The config is verified before it is applied and is applied
  as temporary, so the user's saved layout in `~/.config/monitors.xml` is never
  rewritten ([#22]).
- GNOME no longer keeps a black phantom monitor when a Hermes-KMS connector
  comes up enabled at boot. Loading the module with `initial_enabled=1` — which
  older Hermes-KMS packages wrote into `/etc/modprobe.d/hermes-kms.conf` —
  exposes a connected virtual output before Hermes starts, so Mutter extends the
  desktop onto an output nobody is streaming to. Hermes already disconnected
  that unowned output at startup, but only KWin's layout was repaired
  afterwards; Mutter now gets the same treatment over
  `org.gnome.Mutter.DisplayConfig.ApplyMonitorsConfig`. Because that call is
  all-or-nothing, every config is submitted to Mutter's own VERIFY method first
  and abandoned when the repair would leave no monitor driven.

## [0.5.0] - 2026-08-09

### Added
- NVENC encoding from Hermes-KMS virtual displays. NVIDIA's EGL import of the
  driver's system-memory DMA-BUFs reads the wrong pages beyond the first ones,
  so NVENC sessions capture through a CPU copy of the scanout buffer and feed
  the regular RAM-to-CUDA upload path, at the cost of one memcpy per frame.
  The copy waits on the framebuffer's exported write fence and brackets the
  read with `DMA_BUF_IOCTL_SYNC`, and the frame layout is validated against the
  real DMA-BUF size before mapping. VAAPI keeps the validated zero-copy import,
  so nothing changes for AMD and Intel ([#19]).
- The Web UI updater can now opt in to the rolling Hermes nightly channel with
  `notify_pre_releases` (disabled by default). Nightly checks compare both the
  semantic version and the exact build commit so rolling builds at the same
  version are detected without repeatedly notifying an up-to-date install.
- Experimental Hermes-KMS shared-desktop multi-output support. A single Hermes
  server can assign simultaneous Moonlight clients separate driver outputs,
  capture pipelines, modes, and absolute-input geometry inside the host
  compositor session. Enable it with `hermes_kms_multi_output`; it requires
  Hermes-KMS UAPI 8 or newer loaded with enough `outputs=N` ([#10]).
- Prototype independent client sessions behind
  `hermes_kms_isolated_sessions`. A single Hermes server now allocates one
  Hermes-KMS UAPI 9 DRM card, private runtime directory, compositor,
  application process tree, capture pipeline, and tagged virtual input set per
  client. App profiles select an application-only Gamescope session or a Weston
  desktop session. Independent DRM cards and virtual input devices share stable
  per-card udev/libseat names, and each compositor is assigned the matching
  packaged private seat-broker socket. Missing brokers fail the launch with an
  actionable diagnostic instead of silently falling back to the host seat. The
  feature defaults off and remains explicitly experimental while audio and real
  concurrent-client behavior are validated ([#10]).
- A disposable VM input-isolation test creates real uinput devices for two
  sessions and verifies that udev assigns both the input parent and event nodes
  to distinct `hermes-kms-1`/`hermes-kms-2` seats.
- A runtime container image under `packaging/container`, which runs Hermes on a
  headless sway session with audio, XWayland and an optional Steam Big Picture
  session. It is the practical way to run Hermes on an image-based distribution
  (Bazzite, Silverblue, SteamOS): the userspace lives in the container and only
  the Hermes-KMS kernel module has to exist on the host. Distinct from the
  root-level `docker/`, which holds Sunshine's *build* images and produces no
  runnable host. Adapted from
  [SOVLOOKUP/hermes-sunshine](https://github.com/SOVLOOKUP/hermes-sunshine),
  offered for upstreaming by its author in [#6]; the config paths now follow
  Hermes' own directory (migrating volumes created before that), the Chinese
  package mirrors default to off, and compose builds locally rather than pulling
  a published image. It serves one session only, and does not compose with
  `hermes_kms_multi_output` or `hermes_kms_isolated_sessions` — see its README.
- Browser-console diagnostics on the login, create-password and
  change-password pages. A request that never reaches the host leaves nothing in
  the Hermes log, because it never arrived, and `fetch` rejects with a bare
  "Failed to fetch" — so these failures were invisible from every side at once.
  Each request now logs the URL its relative path resolved to, how long it took
  before failing (an immediate rejection and a stall have different causes), the
  page origin and protocol, the browser, and the short list of things the
  browser refuses to distinguish between: a refused certificate, a reset or
  refused connection, a dismissed client-certificate prompt, or an extension
  blocking it. When the host does answer, the status and response body are
  logged instead. A report can now be a copy of the console rather than a guess.

### Changed
- Hermes-KMS diagnostics now report UAPI compatibility, driver device/output
  counts, multi-output and multi-device capability, selected output numbers,
  private seat-broker readiness, and the client assigned to each active virtual
  display.
- Exclusive virtual-display mode is intentionally ignored while experimental
  multi-output is enabled, keeping physical displays and other clients' outputs
  active.
- Remote Input is rejected while independent sessions are enabled instead of
  falling through to the shared host input devices without an unambiguous
  target seat.
- Hermes keeps its configuration in its own directory. On Linux and macOS it is
  now `~/.config/hermes` (or `$XDG_CONFIG_HOME/hermes`), holding `hermes.conf`
  and `hermes_state.json` instead of `sunshine.conf` and `sunshine_state.json`.
  Hermes previously used `~/.config/sunshine`, the same directory Apollo and
  Sunshine use, so all three shared one credentials file, one apps list, and one
  set of paired clients. On first start Hermes copies an existing
  `~/.config/sunshine` into the new location and renames those two files, so
  installs carry over untouched; the original directory is left in place for
  Apollo and Sunshine. Note that all three still bind ports 47984/47989/47990,
  so only one of them can run at a time ([#14]).

### Fixed
- Virtual-display sessions no longer fail with a 503 on unprivileged Linux
  hosts. `map_display_name()` has no settings manager to consult on Linux and
  always returns an empty string, which wiped `output_name` and left the
  pre-stream encoder probe looking up an empty display. The virtual display's
  own name (e.g. `HERMES-1`) is now kept instead ([#17]).
- `verify_kms()` now accepts a present Hermes-KMS driver, so hosts without
  `CAP_SYS_ADMIN` reach the virtual-display bootstrap instead of aborting
  platform init: these displays are captured through the driver's render node
  and never needed a readable physical framebuffer handle ([#17]).
- Active Hermes-KMS virtual displays are listed in `kms_display_names()`, so
  session display lookups resolve them by name ([#17]).
- EGL is now loaded lazily in `egl::make_display()`. Platform init loads it
  after its capture-source checks, so the virtual-display bootstrap could reach
  the function with a null glad pointer and crash ([#17]).
- `EGLImage` binds now fall back to `glEGLImageTargetTexStorageEXT` when the
  GLES-style OES bind fails, and every capture path checks the result instead of
  continuing with a silently broken texture. NVIDIA's desktop-GL driver rejects
  the OES bind for foreign system-memory DMA-BUF imports with
  `GL_INVALID_OPERATION` ([#20]).
- Distro-packaged CUDA toolkits build again. Dependency include dirs resolve to
  `/usr/include`, and the resulting `-isystem /usr/include` broke GCC's
  `include_next` chain for nvcc; the directory is now marked implicit ([#17]).
- The virtual display watchdog thread is joined on shutdown instead of aborting
  the process from a still-joinable `std::thread` during global destruction.
  Teardown is idempotent, so the watchdog-failure path and the normal shutdown
  can no longer both release the same DRM fds ([#17]).
- The Web UI no longer fails to load on the `.deb` and `.rpm` packages. Both
  packages install the assets to `/usr/share/hermes`, but neither build passed
  `SUNSHINE_ASSETS_DIR`, so the path compiled into the binary fell back to the
  default and resolved to `/usr/assets` — every page the Web UI serves, starting
  with `login.html`, was read from a directory the package never creates. The
  Arch `PKGBUILD` already set the option, which is why only the `.deb` and
  `.rpm` were affected ([#15]).
- The `.deb` and `.rpm` packages now ship the OpenGL shaders the Linux capture
  path loads. The `.deb` copied only `web/` and the top-level asset files, and
  the `.rpm` copied `shaders` as the build-tree symlink CMake creates, which
  dangled once unpacked on the target machine. Both now dereference the full
  asset tree.
- A virtual display created through EVDI now runs at the refresh rate that was
  asked for. The EDID's detailed timing carried a pixel clock tabulated per
  resolution, and every entry worked out to 60 Hz, so a request for 1080p120
  produced an EDID describing a 1080p60 display — the refresh argument was
  accepted and then ignored for every resolution the table covered. The clock is
  now derived from the requested rate, which `edid-decode` reads back as the
  standard 297 MHz / 135 kHz timing for 1080p120. A rate whose clock will not
  fit the descriptor's 16-bit field (4K above roughly 66 Hz) is clamped and
  logged rather than silently wrapping to a nonsense mode.
- Logging in works in Chromium-based browsers again. The config UI listener also
  authenticates Hestia clients by certificate, and OpenSSL requires a session id
  context on any server that does that and also allows resumption — without one,
  resuming a session is a fatal error rather than a fallback to a full
  handshake. The first request of a page load negotiated a fresh session and
  succeeded, so the page rendered; the next one tried to resume and had its
  connection killed. Brave and Chrome reported `ERR_SSL_PROTOCOL_ERROR` and
  `fetch()` a bare "Failed to fetch", while Firefox was unaffected — which made
  this look like a browser quirk rather than a server bug — and it is why only
  requests issued after the page had loaded ever broke. This was the root cause
  behind the login failures in [#14].
- The create-password and change-password forms no longer freeze silently when a
  request cannot reach the host. Neither had a `catch` on its `fetch`, and the
  welcome form cleared its loading flag only on the reply path, so a request that
  never arrived left the button disabled for good with nothing shown on the page
  and nothing in the host log — the failure was invisible from both ends. Both
  now report the reason, and a non-200 reply names its status instead of always
  claiming "Internal Server Error" ([#14]).
- The `.deb` and `.rpm` packages now declare every library the executable links
  against. `CPACK_DEBIAN_PACKAGE_SHLIBDEPS` is off, so nothing derives these
  from the binary and the hand-written lists had drifted: both were missing
  libglvnd (GLX/OpenGL), libICE, libSM, libXext and the wayland cursor, egl and
  server libraries, and the `.deb` was also missing `libva-x11`. Some were
  pulled in transitively by Qt, which is why this did not always fail, but on a
  minimal install it produced a package that could not start. The `.rpm` also
  required `libopusenc`, which Hermes does not link, while missing `opus`, which
  it does. Package names were verified against Debian trixie and Fedora 41.
- A missing Web UI asset is now an error instead of a blank page. The page
  handlers wrote whatever `read_file()` returned, and that is an empty string
  when the file is absent — which it reports only at debug level — so a build or
  package whose assets are not where `SUNSHINE_ASSETS_DIR` says served an empty
  `200`. The browser showed white, the log said nothing, and there was no way to
  tell it apart from the UI being broken. Requests now fail with a `500` naming
  the path in the log, and startup says so outright if the assets are not there,
  rather than leaving the first visitor to find out.
- Setting credentials from the command line now works when the state file is
  unreadable. `save_user_creds()` refused to write anything if it could not
  parse the existing file, so `hermes --creds` — the documented way out of a
  lost or broken Web UI password — was disabled by the exact condition that
  makes you need it, leaving no recovery short of deleting the file and losing
  every paired client. The unreadable file is now moved to
  `<state file>.unreadable` and a fresh one written, so the paired clients are
  still recoverable from the copy ([#14]).
- Activating a virtual output no longer gives up on a compositor that has not
  published its output layout yet. `configure_virtual_output()` retried a head
  that had not appeared, but treated an output-management manager that had not
  sent its first `done` event as a hard failure on the very first attempt — so a
  compositor sitting at zero outputs, such as a headless session or a container
  that has just started, lost a race against its own hotplug and reported
  "output-management returned no complete output layout". Both conditions now
  retry on the same footing. Reported by @SOVLOOKUP, who worked around it
  downstream by keeping a placeholder output alive so the layout was never empty
  ([#6]).
- The config UI no longer makes browsers prompt for a client certificate. Its
  listener also serves the Hestia API, so it requests a client certificate on
  every connection while advertising no acceptable CAs — which a browser reads
  as "any certificate will do" and answers with a selection dialog. Dismissing
  that dialog aborts the connection and the login page reports
  `Failed to fetch`. Hermes now advertises its own certificate as the only
  acceptable CA, so browsers find no match and send an empty certificate
  silently. Paired Hestia clients present their certificate regardless of what
  is advertised, so API authentication is unchanged ([#14]).
- A failed port bind now says that another host is probably already using the
  port, instead of only reporting the error. The nvhttp message also printed the
  HTTPS port twice rather than the HTTP and HTTPS pair it claimed to list.
- KDE exclusive mode now blanks every physical monitor instead of only the
  primary one. On a multi-monitor desktop the secondary screens stayed lit and
  kept showing the local session while streaming. Crash-recovery state records
  all disabled outputs with their priorities, and ending the session restores
  each of them to the priority it had before the stream ([#12]).
- Cancelling an isolated launch now signals its in-progress preparation and
  compositor wait, including the atomic handoff into the active-runtime
  registry, so a late runtime cannot appear after `/cancel` returned.
- Cancelling after HTTP launch but before the RTSP handshake now invalidates
  the pending launch, and the per-client terminate action also stops that
  client's active stream without affecting other clients.
- Re-enabled update notifications after the Hermes rebrand and pointed stable
  and nightly release checks at `Open-Pantheon/Hermes` instead of Apollo upstream.
- Renamed the Arch/CachyOS package to `hermes-streaming` because `hermes` is an
  unrelated PAM authentication package in the AUR. The new package conflicts
  with that package and replaces only legacy Hermes streaming packages older
  than `0.5.0`; the executable, service, assets, and user configuration paths
  remain unchanged.

## [0.4.1] - 2026-07-28

### Changed
- Replaced the forked Linux libnotify/AppIndicator tray backend with the current
  upstream `tray` Qt 6 backend. CMake, CI, Arch, Debian, RPM, Homebrew, and local
  build dependencies now use Qt 6, and the tray submodule points upstream again.
- Hermes-KMS setup now recommends `initial_enabled=0`, so the virtual connector
  remains disconnected until Hermes owns it for an active stream.
- Refreshed build-compatible dependency submodules while retaining the
  deliberately pinned `nanors` and `libdisplaydevice` revisions.

### Fixed
- Packaging no longer claims Sunshine/Apollo-owned udev, module-load, desktop,
  metainfo, or icon paths, allowing Hermes to be installed alongside them
  without file conflicts ([#8]).
- KDE: turning exclusive virtual-display mode off no longer allows a stale KWin
  virtual-only layout to blank the physical monitor on a later boot or hotplug.
  Hermes reapplies the complete pre-session layout and disconnects legacy
  unowned Hermes-KMS outputs enabled at module load ([#9]).
- KDE exclusive mode now persists monitor recovery state before disabling the
  physical output, refuses the transition if that state cannot be written, and
  retains it until restoration succeeds.
- wlroots: an initially empty but complete output-manager snapshot now reaches
  the existing retry loop, allowing an asynchronously hotplugged virtual
  connector to appear instead of failing immediately ([#6]).
- Tray shutdown no longer uses the synchronous libnotify close path that could
  hang Hermes when the desktop notification service was unresponsive.
- Clean clones can fetch the pinned FFmpeg build dependencies again after the
  former upstream `dist` revision became unreachable.

[#2]: https://github.com/Open-Pantheon/Hermes/issues/2
[#71]: https://github.com/Open-Pantheon/Hermes/issues/71
[#6]: https://github.com/Open-Pantheon/Hermes/issues/6
[#8]: https://github.com/Open-Pantheon/Hermes/issues/8
[#9]: https://github.com/Open-Pantheon/Hermes/issues/9
[#10]: https://github.com/Open-Pantheon/Hermes/issues/10
[#12]: https://github.com/Open-Pantheon/Hermes/issues/12
[#14]: https://github.com/Open-Pantheon/Hermes/issues/14
[#15]: https://github.com/Open-Pantheon/Hermes/issues/15
[#17]: https://github.com/Open-Pantheon/Hermes/issues/17
[#19]: https://github.com/Open-Pantheon/Hermes/issues/19
[#20]: https://github.com/Open-Pantheon/Hermes/issues/20
[#18]: https://github.com/Open-Pantheon/Hermes/pull/18
[#22]: https://github.com/Open-Pantheon/Hermes/issues/22
[#33]: https://github.com/Open-Pantheon/Hermes/issues/33
[#23]: https://github.com/Open-Pantheon/Hermes/issues/23
[#25]: https://github.com/Open-Pantheon/Hermes/issues/25
[#28]: https://github.com/Open-Pantheon/Hermes/issues/28
[#29]: https://github.com/Open-Pantheon/Hermes/issues/29
[#34]: https://github.com/Open-Pantheon/Hermes/issues/34
[#35]: https://github.com/Open-Pantheon/Hermes/issues/35
[#36]: https://github.com/Open-Pantheon/Hermes/issues/36
[#40]: https://github.com/Open-Pantheon/Hermes/issues/40
[#41]: https://github.com/Open-Pantheon/Hermes/issues/41
[#43]: https://github.com/Open-Pantheon/Hermes/issues/43
[#50]: https://github.com/Open-Pantheon/Hermes/issues/50
[#52]: https://github.com/Open-Pantheon/Hermes/issues/52
[#57]: https://github.com/Open-Pantheon/Hermes/issues/57
[#58]: https://github.com/Open-Pantheon/Hermes/pull/58
[#61]: https://github.com/Open-Pantheon/Hermes/issues/61
[Hermes-KMS #13]: https://github.com/Open-Pantheon/Hermes-KMS/issues/13

## [0.4.0] - 2026-07-02

### Added
- Appliance-mode groundwork (dormant): an `appliance_mode` config flag (off by
  default) and a read-only `platf::appliance_readiness()` that reports whether
  the host could boot straight into a headless/Gamescope streaming session
  (Gamescope availability, virtual-display availability, autologin detection,
  session environment). Surfaced under `appliance` in the diagnostics runtime
  view. No boot/login orchestration exists yet and enabling the flag has no
  runtime effect — this only paves the way for a future activation path.

### Changed
- CI now gates every package build on the test suite (`build-*` jobs
  `needs: [test]`), so nothing is compiled, released, or published as nightly
  unless the tests pass first. Pushing a `vX.Y.Z` tag re-runs test → build →
  release to promote a nightly into a stable, freshly built release.
- Package and install paths rebranded from `apollo` to `hermes` so Hermes can
  be installed **side by side** with the `apollo` (AUR) and `sunshine` packages:
  package `hermes`, binary `/usr/bin/hermes`, assets `/usr/share/hermes`, unit
  `hermes.service`, and the `hermes-monitor-recovery` helper (with its state dir
  moved to `~/.local/state/hermes`). No `provides`/`conflicts` are declared —
  nothing collides. Artemis protocol extensions and the internal Windows service
  name are unchanged, so client compatibility is preserved.
- CI builds the Arch package straight from the `PKGBUILD` via `makepkg`, so CI
  and a local `makepkg -si` produce the identical `hermes-*.pkg.tar.zst`. Removed
  the orphan `build-pkg.sh` (stale, hardcoded to 0.1.0 and the old evdi
  dependency).

## [0.3.0] - 2026-07-01

### Added
- Hermes-KMS driver diagnostics symmetric with EVDI: a `HERMES_KMS_DIAGNOSTIC`
  probe distinguishes module-not-loaded, module-not-installed, DKMS build
  failure, UAPI-too-old, missing-capabilities, and device-node-missing, exposed
  via a new `GET /api/hermes-kms/status` endpoint and the `hermesKmsInfo` block
  in `/api/config`.
- Manual install/repair tutorial for the Hermes-KMS backend in the Audio/Video
  tab, with per-diagnostic steps and the exact DKMS commands.
- Home page now surfaces driver-not-ready warnings for the selected
  virtual-display backend (EVDI or Hermes-KMS) and points to the Audio/Video
  install guide.

### Changed
- `scripts/bump-version.sh` now also updates the PKGBUILD `pkgver` (and resets
  `pkgrel` to 1), keeping the version shown in the WebUI/logs in lockstep with
  the `VERSION` file.

### Fixed
- `makepkg -si` no longer aborts on a fresh clone: `evdi` moved from a hard
  dependency to an optional one (it is AUR-only and needed only at runtime for
  virtual displays).
- Desktop entry: corrected the icon reference (`apollo`, not `apollo.svg`) and
  the launch command (`systemctl start --user`, previously the broken `--u`).
- Application description now mentions the Hestia and Artemis clients instead of
  only Artemis.

## [0.2.0] - 2026-06-30

### Added
- Single-source version scheme: the top-level `VERSION` file drives the
  CMake project version, packaging, and the version shown in the WebUI/logs.
- `scripts/bump-version.sh` to bump the version and tag a release in one step.
- Rolling `nightly` prerelease published from `main` on every successful build.
- Diagnostics now report the live stream resolution (`pipeline.width`/`height`).
- Diagnostics consume the Hermes-KMS `GET_METRICS` ioctl and expose a
  `hermes_kms` block (frame updates, acquires, DMA-BUF exports, frame waits,
  hotplugs, output enable/disable counts, and timings) when the `hermes_kms`
  backend is selected.
- Reconnection/termination observability in the diagnostics `sessions` block:
  `awaiting_reconnect`, `ms_since_last_end`, `total_ended`, and
  `client_lost_count`.

### Changed
- `package.json` renamed from `sunshine` to `hermes` and versioned at 0.1.0.
- Debian and RPM packaging now read the version from the `VERSION` file
  instead of a hardcoded value.
- The git-fallback versioning treats `main` as a release branch (no commit
  hash suffix), matching `master`.
- The systemd user service now orders after `graphical-session.target` and
  imports the session environment (`DISPLAY`/`WAYLAND_DISPLAY`/`XDG_RUNTIME_DIR`,
  audio socket, session bus), so capture and launched apps inherit what they
  need instead of failing when started at login.

### Fixed
- CI: install GBM (`libgbm-dev` / `mesa-libgbm-devel`) so the Linux builds
  compile `src/platform/linux/wayland.cpp`.
- CI: correct the Windows MinHook package name and add Node.js/npm to MSYS2.
- CI: stop the Debian job failing on a redundant self-`mv` of the `.deb`.

## [0.1.0] - 2026-06-29

### Added
- Initial versioned baseline of Hermes: an Apollo-derived Linux game-streaming
  host with low-latency virtual displays via Hermes-KMS (zero-copy DRM/KMS),
  EVDI still supported, and Hestia/Moonlight/Artemis protocol compatibility.

[Unreleased]: https://github.com/Open-Pantheon/Hermes/compare/v0.8.0...HEAD
[0.8.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.7.0...v0.8.0
[0.7.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.6.0...v0.7.0
[0.6.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.5.1...v0.6.0
[0.5.1]: https://github.com/Open-Pantheon/Hermes/compare/v0.5.0...v0.5.1
[0.5.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.4.1...v0.5.0
[0.4.1]: https://github.com/Open-Pantheon/Hermes/compare/v0.4.0...v0.4.1
[0.4.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.3.0...v0.4.0
[0.3.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.2.0...v0.3.0
[0.2.0]: https://github.com/Open-Pantheon/Hermes/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/Open-Pantheon/Hermes/releases/tag/v0.1.0

