# Deferred work and known limitations

This file records both deferred work and important limitations of the current
implementation. An active limitation must also appear in its subsystem plan;
the subsystem plan is authoritative for sequencing and acceptance. No item is
accepted behavior merely because it is documented here.

## Graphics and display

### Windows Qt 6.12 validation limits

The [December update](plans/cross-cutting/2026-12-18-dependency-upgrades.md)
passes the Windows fullscreen scenario, including the maximized transition
that timed out in October. See the [stage 0 trace](research/2026-12-18-dependency-upgrades.md#windows-fullscreen-trace)
for the distinct cursor timing issue. The corrected HDR checks pass on
D3D11; Metal and Wayland Vulkan still need native runs. Qt 6.12.1 lint
flags the `fullscreen` property on a `QObject` in `PlayerPage.qml`.

Qt6.12 QML lint exits successfully but reports renamed-type warnings in existing
QML imports. A style/import cleanup is separate work. macOS6.12 execution,
native monitor-transition acceptance and hosted Qt6.12 packaging remain open.
See the [delivery evidence](plans/video-rendering/2026-10-24-tone-mapping-controls.md)
and [video plan](subsystems/video-rendering/PLAN.md).

### Wayland SDR fallback after HDR rejection

The [Vulkan source comparison](research/2026-12-18-presentation-contracts.md#qt-presentation-checks)
found an ordering where older Qt could reuse an unpaired HDR color space
for an SDR request. No driver reproduction yet. Check the actual selected
pair and protocol trace on native Wayland before adding another format gate.

### Absolute PQ platform support

Absolute PQ is available only on Windows HDR scRGB with known physical white
and range. macOS relative EDR and the current Wayland perceptual surface remain
adaptive. Extending support requires a native absolute-luminance contract;
shared renderer arithmetic alone is insufficient. Physical display measurements
and native HDR/SDR monitor-transition checks remain manual validation.

### Remaining macOS native-hardware and packaging validation

The Apple-Silicon macOS path now runs QRhi Metal presentation, direct
Metal/MoltenVK video-target interop, AppKit relative EDR observation,
VideoToolbox NV12/P010 import, subtitles, seeking, and cubeb AudioUnit playback
on the available Apple M2/macOS 26 host. That host's built-in display reported
current EDR headroom `1.0` and potential headroom `2.0`. Physical output above
SDR white, live HDR/SDR switching, brightness/headroom changes, hotplug,
sleep/wake, and paused-frame behavior across those changes remain
native-hardware checks. One user-confirmed multi-display move and return now
preserve video, UI color, and EDR mapping after QRhi reapplies the Metal layer's
presentation declaration. Playback is user-confirmed audible on the current
macOS default device; a live system-default route change remains unverified.

Packaging is intentionally after the non-packaging port. It must build and
inspect a self-contained bundle, close Qt/plugin/native-library dependencies,
verify the signature/runtime from outside the build tree, and rebuild the
vcpkg dependency archives for the declared macOS 13 floor. The current cached
archives were built for the newer host target, so the application binary's
`minos 13.0` load command alone is not a macOS 13 compatibility claim. Intel,
notarization, and App Store distribution remain out of scope.

One direct fullscreen smoke passed and interactive fullscreen works in
user-confirmed playback. Repeated live-desktop AppKit automation was sensitive
to concurrent user input and is not registered as a deterministic CTest.
Revisit automation only with reproducible supported-environment evidence or a
controlled boundary; do not add timing or event-order workarounds.

### Remaining decoded-video coverage and cross-platform hardware import

The explicit video surface, narrow final compositor, persistent libplacebo
renderer, and direct D3D11 QRhi target bridge now exist. Their analytic input
proves relative sRGB plus one fixed 1000-nit BT.2020/PQ signal across 80-, 100-,
and 203-nit reference-white values on a constant 600-nit target. This covers
the reference-white-relative target conversion from libplacebo's fixed
203-nit coordinate system, no-expansion behavior while the source fits,
highlight compression when it does not, and exactly one final Windows scRGB
scale. A retained software `AVFrame` path demuxes and decodes pinned lossless
RGB, compressed SDR, and four-frame Main10 HEVC fixtures. The HDR corpus covers
static PQ mastering/content-light metadata and analytical patches, two HLG
targets, two frame-local HDR10+ scenes, and mapped Dolby Vision Profile 8.1
reshape data. A deterministic FFV1 fixture covers compressed limited-range
BT.709 YUV420P and non-square-pixel aspect fitting. The Windows graphics domain
owns a video-capable,
multithread-protected D3D11 device. H.264/NV12 and Main10 HEVC/P010 scenarios
prove exact-size same-device import with one GPU copy, zero CPU transfers,
four-edge agreement with software decode, and observable software fallback.
Windows P012/P016 capture, affected production-file validation, demonstrated
CPU fallback needs and real device-loss injection remain required. The Linux
VAAPI/DRM PRIME importer is implemented and native Intel Arrow Lake NV12/P010
captures plus continuous turnover/seek pass. AMD captures, unsupported
modifier/export fault injection, and asynchronous busy-surface retirement
stress remain unverified. NVIDIA-specific decode and cross-GPU copies are
not part of this initial VAAPI path. macOS H.264/NV12 and Main10 HEVC/P010 direct import are capture-validated across
multiple frames.
General display-matrix rotation still lacks a dedicated render capture.

All SDR, PQ/HDR10, HLG, HDR10+, and Dolby Vision inputs use the same
FFmpeg/libplacebo path. Static PQ has the strongest numerical evidence. The
tested HLG behavior is accepted for display-relative playback, but does not
claim absolute-reference monitoring; a focused upstream physical-peak/output-
coordinate separation remains the next option if measurements reject it.
HDR10+ and Dolby Vision support is proven only for the checked-in sequences,
not every profile, target trim, or enhancement-layer path. Broader BT.601,
BT.2020 SDR, full-range, 12-bit, chroma-location, contradictory-metadata, and
dynamic-HDR profile coverage remains deferred. None of those gaps justifies a
parallel source parser, decoder, or color pipeline.

Windows Advanced Color propagates validated native display primaries to
libplacebo separately from the extended-linear BT.709 coordinate basis. macOS
propagates the active display profile's native RGB matrix primaries and white
through LittleCMS. LUT-only and otherwise unrepresentable display profiles use
the shared unknown-gamut fallback; no named-gamut approximation is retained.
On the DELL U2725QE, the active macOS HDR profile exposes exact BT.2020 while
Windows reports narrower primaries. The profile can describe an encoding
envelope; it is not a verified physical-gamut authority. Resolving the physical
mapping target remains open; see the
[native profile evidence](research/2026-10-25-macos-display-profile-gamut.md#external-hdr-profile-can-describe-an-encoding-envelope).
Managed Wayland propagates explicit preferred
target primaries with a preferred-primary-volume fallback. A real D3D11
renderer-boundary capture proves the shared fallback/P3 math before OS
presentation. External macOS display/profile-change acceptance, Wayland
compositor/display behavior, and physical gamut verification remain deferred, so the project does
not yet make a measured cross-platform wide-gamut-output claim.

Managed Wayland declares the post-mapping composition volume when the optional
mastering feature is supported, using asynchronous descriptions and capability/
rejection fallback. Native acceptance of that optional path, paused updates, resize during a pending
description, multiple-output behavior, and physical double-mapping assessment
remain unvalidated. The December change bounds final BT.2020 components to
the whole-nit target regardless of white point. Saturated highlights may
clip and rounding can still put a scaled peak over a compositor's threshold.
See the [source analysis](research/2026-12-18-presentation-contracts.md).
See ADR 0039 and the color-pipeline delivery plan; the original volume work is
recorded in ADR 0027 and the September 2026 adaptation plan.

Track under graphics milestone 5 and the active testing plan.

### Native WCG SDR eligibility and macOS SDR declaration

Windows/macOS WCG SDR enablement is explicitly outside the shared color-pipeline
refactor. Inspected Qt 6.11.1 D3D11 gates FP16 scRGB on active HDR in both its
support query and creation path. Metal's query requires potential EDR above one,
as does SunPlayer's selection, although Metal creation does not repeat that gate.
The current routes therefore do not deliver the intended WCG SDR-only output.

SunPlayer now explicitly tags Metal SDR as sRGB with EDR disabled. The new
`mac-metal-layer` test still needs a macOS run; verify the physical result
after a live profile change and a move from EDR to SDR and back. Alternative
SDR encodings and Qt gate changes are separate work. Existing Linux managed
WCG SDR and HDR output remain in scope
for preservation, without adding new output modes. See the
[source audit](research/2026-10-22-color-pipeline-simplification-evidence.md#native-output-audit-current-limitations-not-implementation-work)
and [delivery plan](plans/video-rendering/2026-10-21-color-pipeline-simplification.md).

### Native mapping ownership and target interpretation

The former stable PQ surface receives another HDR-to-SDR mapping on inspected
Mutter 50.1. The implemented SDR/PQ selector now chooses matching SDR on SDR
outputs to avoid that branch. Native transition acceptance is still pending.
Mutter's preferred HDR description can expose the PQ/BT.2020 encoding envelope,
not a measured physical panel peak/gamut. Neither the new selector nor the
shared black-coordinate correction proves physical output accuracy.

The [SDR/VirtualBox brightness investigation](research/2026-10-22-linux-sdr-virtualbox-brightness.md)
identified an sRGB-pixels/gamma-2.2-interpretation mismatch in the VM reference
and reproduced it with temporary XWayland builds. Those experiments were
discarded. Whether the compositor's reported SDR minimum is suitable for
tone mapping remains unresolved, as does the separate HDR-versus-SDR
brightness comparison; the VM appearance is not a clean color reference.

On macOS 15+, `CALayer.toneMapMode` offers an explicit `never` setting for
already mapped content. Qt 6.11.1 does not set it. Nil CAEDRMetadata alone should
not be described as controlling all modern tone-mapping mechanisms; this is
not a demonstrated current macOS rendering defect. On Windows, QRhi's requested
format getter does not independently verify native allocation/declaration after
D3D11 fallback or color-space failure. Qt 6.12.1 fixes the mixed-DPI
monitor lookup, not this separate theoretical mismatch. Defer native
inspection until there is a reproducible SunPlayer failure.

See the [native-contract investigation](research/2026-10-22-native-color-presentation-contracts.md)
and the active [video-rendering plan](subsystems/video-rendering/PLAN.md).
These limitations constrain complete app-owned-mapping claims. A physical-target
subsystem, Windows/macOS WCG workaround and broader mapping-ownership controls
remain separate work.

Replacing the manual Wayland declaration writer with Qt is a separate,
non-blocking follow-up to shared color simplification. The existing surface
controller can keep protocol capabilities, pending descriptions and rejection
handling private while exposing the effective pixel encoding and activation
outcome. A Qt writer can coexist with our feedback observer, but the checked
Qt APIs do not yet demonstrate equivalent runtime retagging, rejection recovery,
explicit luminances or useful output-volume hints. Preserve existing Linux WCG
behavior until an equivalent path is established; do not create a generic
metadata framework or Windows/macOS placeholder implementations for this work.

### Color-pipeline refactor acceptance

The shared target, headroom-selected operator, affine working coordinates and
generated output transfers are implemented (ADR 0039). Linux Debug passes 41/41
CTests, including final-encoding GPU oracles; Release and QML lint pass. Evidence is tracked in the
[delivery plan](plans/video-rendering/2026-10-21-color-pipeline-simplification.md).
This change has not been executed on Windows/macOS here; historical platform
captures are not a substitute for rerunning the affected paths.

A required hidden-window host test now covers native v2 readiness/assignment,
pending replacement and primary changes with synthetic display/generation
inputs and injected rejection, including same-contract SDR fallback. It never
shows the window, submits swapchain buffers or recreates a graphics device.
Native engine acceptance still needs paused SDR→PQ→SDR presentation,
primaries-only changes without swapchain recreation, surface recreation and
matching declaration/buffer commits with retained window/device/media lifetime.
Neither the controller test nor offscreen pixels prove that complete boundary.
Physical display output and compositor-specific HDR mapping remain separate
limitations.

### Qt private API compatibility

The implementation uses `Qt6::GuiPrivate`, QRhi private headers, and on Linux
`Qt6::WaylandClientPrivate`. Windows and macOS pin Qt 6.12.1 exactly; Linux
accepts system Qt 6 from 6.10.2. The 6.11/6.12 Linux combinations still need
native acceptance. Recheck QRhi's HDR10 candidates when updating. Updating
either family requires deliberate compile and
runtime validation of resource creation, `QQuickRenderControl`, swapchain HDR
information, surface loss, device recovery, and the matching Wayland private
ABI where applicable. Narrow wrappers reduce exposure but cannot remove this
maintenance cost. A Qt version containing qtdeclarative commit
`bd1da1d7972f02a3be6e872a5fa05f73556d56d3` may make SunPlayer's explicit macOS
native-dialog parent binding redundant; remove it only after native and forced
non-native dialog paths are both verified with the new Qt build.

### Runtime HDR validation and graphics tests

Headless graphics tests capture QRhi- and libplacebo-produced RGBA16F surfaces
plus SDR, extended-linear, and BT.2020/PQ composition. WSLg exercises the real
native-Wayland Vulkan/QRhi/libplacebo software path, but supplies neither a
native GPU nor a managed HDR display. The project still has no recorded cross-
display runtime matrix, HDR swapchain capture, maintained renderer image
corpus, deterministic device-loss test, or automated physical HDR validation.
Presentation behavior must not be treated as portable or colorimetrically
verified until those tests exist.

### Flattened translucent Qt Quick content

Qt Quick composites the interface into one texture before the final shader
decodes the flattened layer to linear light. Overlapping translucent elements
are therefore not perfectly colorimetric. The current mostly opaque UI accepts
this limitation. Measure visible impact before considering per-item linear
composition or another integration shape.

### Incomplete redirected input

Mouse, wheel, and keyboard events are forwarded to the redirected Quick window.
Touch, tablet, input methods, accessibility, and richer pointer semantics are
not integrated. The visible native window directly accepts one copy-only local
file drop as an application command; general QML drag targets and redirected
drag-event semantics remain unimplemented.

Address as part of the application/UI shell rather than adding isolated event
forwarders without an input model.

### Native presentation-error validation

Plausible presentation failure now stops the failed engine generation and
offers the applicable platform-styled Retry, Restart, Report a bug, and Quit
actions. Media errors separately retain Retry, Restart, Open another, Report a
bug, and Quit. Descriptor and QML command routing are deterministic; fresh-
generation presentation retry, native macOS/Wayland dialogs, and real driver/
device-loss exhaustion still need stronger platform evidence.

### One window and one presentation domain

The current ownership model assumes one `PresentationWindow`, one QRhi, and one
target display at a time. Multi-window playback, picture-in-picture, mirroring,
and simultaneous rendering for displays with different HDR targets are
deferred until a single-window playback pipeline is dependable.

### Full-window RGBA16F UI cost

Redirected Qt Quick uses a full-window RGBA16F texture and a final fullscreen
pass. This is accepted for explicit composition. Memory bandwidth, power, and
damage behavior must be profiled with real playback before optimizing the
integration or adding platform-specific variants.

### Additional display capability diagnostics

`PresentationOutputState` applies a fixed preference between Windows Advanced
Color data and QRhi swapchain data. It does not expose maximum full-frame
luminance, detailed raw capability provenance, calibration identity, or user
overrides. Add a raw fact only when renderer policy or a concrete support
diagnostic consumes it; rendering continues to use one effective semantic
target.

Stable DisplayConfig identity, a custom greatest-intersection selector,
topology generations, confidence scores, and a general asynchronous probe
pipeline are not planned correctness mechanisms. Windows' cached HWND-bound
`DisplayInformation` remains the Advanced Color authority. Native identity and
topology data may be added locally for diagnostics or adapter enumeration if a
real backend need appears.

### ICC transforms and calibration fallbacks

Embedded source ICC bytes remain owned by retained FFmpeg frames and are
diagnosed, but SunPlayer does not currently apply them on any platform. The
render-local libplacebo frame clears both ICC handles so Ubuntu's LCMS-enabled
system build cannot silently diverge from the LCMS-disabled Windows build.
Enabling source-ICC rendering requires consistent LCMS packaging, semantic
profile validation, and an ICC-versus-scalar policy.
Initial support should be limited to validated SDR RGB profiles; ICC combined
with PQ, HLG, HDR10+, or Dolby Vision remains unsupported pending a separate
target model or upstream-supported integration.

SunPlayer relies on the operating system or compositor for final display-profile
calibration on managed paths: Windows Advanced Color, implemented macOS
ColorSync/EDR surface declaration, and the implemented SunPlayer-owned Wayland
version-2 managed SDR and HDR10/PQ declarations selected from current display state.
Managed Wayland HDR presentation and complete SDR rollback are implemented;
broader compositor/GPU/display validation and any future version-1
compatibility remain deferred. Ordinary Windows DirectX SDR
output with Advanced Color inactive and native Wayland without a usable
managed-SDR capability are unmanaged sRGB-assumed fallbacks.
Application-managed display ICC is deferred; if implemented it must transform
the complete post-QRhi composition rather than video alone.

## CI and release engineering

### AppImage distribution coverage

Qt's Linux portal platform theme does not forward application dark-scheme
requests to its base theme in the checked Qt 6.10/6.11 sources. Shared controls
now handle light palettes correctly without changing portal selection or
introducing Linux theme policy into Windows/macOS UI. Native Windows/macOS
control appearance and complete keyboard traversal still need desktop checks.
The existing transport auto-hide policy does not pin controls for keyboard
focus; that policy is outside the current contrast/focus-indicator fix.

The Docker-built Ubuntu 26.04 x86-64 AppImage passes isolated QML/A/V smoke
and a native Intel VAAPI playback check. AMD VAAPI, NVIDIA Vulkan presentation,
older-distro portability, normal FUSE-mounted launch and physical HDR output
remain unverified for this package. The native check used Docker's device and
socket mounts plus the host iHD driver; it did not establish portal power
inhibition because the container could not connect to the session bus.
A packaged `--fullscreen-smoke` attempt continued rendering but timed out in
stage 0 waiting for cursor idle (`cursorHidden=0`), before fullscreen entry.
This is not packaged fullscreen acceptance; repeat in a controlled desktop
session or check fullscreen manually rather than changing player timing here.
A later native playback rerun decoded with Intel VAAPI and presented all audio
but timed out without distinct video-presentation revisions; repeat visible
playback in a controlled session. The desktop-integration rebuild passes
isolated A/V and icon rendering, and its native Qt probe dispatches portal
`OpenFile` using the host Yaru theme. Picker visual parity remains a manual
desktop check.
The initial runtime baseline intentionally requires compatible host graphics
libraries instead of bundling vendor drivers or adding loader fallbacks.
The CI/release configuration is locally checked but has not been pushed or
executed on hosted runners. See the
[delivery evidence](plans/cross-cutting/2026-10-17-docker-appimage.md).

### Hosted hardware and mixed-test coverage

Generic Windows CI builds the complete codebase but excludes CTests labeled
`device` or `gpu`. A future dedicated Windows runner with a supported physical
GPU and audio endpoint should run the full suite, including D3D rendering,
D3D11VA, Advanced Color, HDR scenarios, and real cubeb output. The
`ffmpeg-video-decode` group no longer requires that runner on Windows.

Linux hosted CI uses lavapipe and a Pulse null sink. A VAAPI/DRM PRIME hardware
runner, an HDR/display lab, and physical-audio/default-route scenarios remain
separate future lanes. Windows now has a narrow CMake-install-to-MSIX path using
Microsoft `winapp` and a manual GitHub release path that wraps the Store MSIX
and application symbols in an `.msixupload`. The first hosted release run,
clean-machine verification, Partner Center certification, and Store submission
remain release gates.
macOS CI remains deferred until its bundle/deployment contract and useful
hosted-versus-native-hardware test split are defined.

## Application and player

### Client-side window corner rounding

Explicitly deferred by the user on 2026-10-17. Keep SunPlayer's application-
drawn window body square and opaque while investigating exterior shadows and
fullscreen/maximized/tiled behavior. Do not add radius state, rounded final-
composition coverage or desktop-specific corner negotiation to that work.
Compositor-owned SSD appearance is unaffected. Preserve the findings in the
[CSD research](research/2026-10-17-wayland-csd-shadows-and-rounding.md); active
scope is in the [delivery plan](plans/ui/2026-10-17-wayland-csd-frame-effects.md).

### Native Wayland shadow visual acceptance

The Linux-only shadow has protocol/pixel regression coverage, including tiled
state-only transitions and bounded buffer recovery. Physical HDR desktop
blending, fractional/mixed-monitor visual quality, live pointer resize and
desktop snap interaction still need native acceptance. Do not expand this into
theme discovery, rounded corners or another presentation backend; see the
[delivery plan](plans/ui/2026-10-17-wayland-csd-frame-effects.md).

### Debug Wayland fullscreen smoke and media-seek timing

The 2026-10-17 shadow delivery run found the isolated Weston/pixman Debug
fullscreen smoke timing out at stage 7 while restoring maximized state
(`windowState=0`). A binary using the same Debug objects with shadow creation
disabled reproduces it; the pre-change Release binary passes. Investigate the
existing Qt/native fullscreen restoration versus smoke ordering separately
from cosmetic shadow ownership. The decoration protocol regression itself
passes fullscreen/maximized/tiled transitions.

The full 37-test run also had one
`MediaSessionTest::interFrameSeekPublishesRequestedFrame` timeout waiting for
`seeking()` to clear; `media-session` passes alone on retry. No media code was
changed. Preserve this as a timing/reproducibility finding rather than silently
claiming a completely clean first suite run.

### Wayland decoration negotiation is not observable through public Qt API

SunPlayer selects system decoration when xdg-decoration is advertised and
application chrome when it is absent. Advertisement does not guarantee that
the compositor's final choice will be server-side, while Qt does not expose
that result publicly. A compositor that advertises the protocol but selects
client-side mode can therefore leave the Vulkan window undecorated. This rare
mismatch is accepted for the current high-level integration; do not add a Qt-
private listener, compositor allowlist, or runtime ownership switch without a
reproducible supported-environment failure.

### Remote media input, source read-ahead, and Jellyfin

Local files and Jellyfin Direct Play now share `MediaInput` and native FFmpeg
HTTP/range/TLS, with bounded reads, cooperative cancellation and video-only
Buffering. Existing packet/PCM/frame budgets remain; no source-byte cache.
Kernel-blocked mounted-filesystem reads remain uncontained and remote seeking
still reopens/probes. Custom AVIO, read-ahead, caching, reconnect/retry and
packet-duration budget work require measured need.

Jellyfin V1 defers Quick Connect, multiple accounts, search,
auto-next/queues, periodic/background/offline sync, external subtitles,
remux/transcoding/HLS, and server plugins. Crashes/network failure can lose
progress since the last final report. The initial real-server version and
end-to-end acceptance will be recorded when the user tests their server.
Native secure-store save/restore/delete/failure acceptance, Windows/macOS
builds and packaged HTTPS remain pending on their respective hosts; these were
not attempted on Linux. AppImage requires a host keyring service to remember
login. See [Jellyfin](subsystems/jellyfin/README.md),
[media input](subsystems/media-io/README.md), and the
[delivery plan](plans/cross-cutting/2026-10-18-jellyfin-client.md).

### Pre-Qt startup diagnostics

The bounded session logger is installed after `QGuiApplication` exists and
command-line options have been parsed. A missing or unloadable Qt platform
plugin can therefore fail before the session file is available. The packaged
application test covers the normal deployed runtime, but a future early
bootstrap or launcher should capture loader/platform initialization failures
without duplicating SunPlayer's command-line and logging policy.

### Playback lacks physical audio-device replacement

The thin QML Player now continuously demuxes, decodes, schedules, and presents
local video with bounded packet/frame channels, working play/pause/replay, and
a position/duration seek timeline. Seeking, hardware-import fallback, and
graphics-device recovery share a fresh-context, keyframe-anchored restart and
preserve the logical position.

The production session now uses one-open A/V packet routing, real FFmpeg audio
decode, libswresample conversion, a common nonzero timeline, and either bounded
controlled output or the system-default cubeb route on Windows, macOS, and
Linux.
Presented audio is the ordinary master clock; video-only media uses a monotonic
clock, and video continuing after audio drain uses an explicitly anchored
monotonic tail. The active graphics capability and whole-operation hardware
fallback pass through the same media operation, so audio never requires a
second `AVFormatContext`.

Short device underruns already map to hold silence without advancing media.
Sustained holds now enter a visible `Buffering` interruption, freeze the
timeline, and remain separate from explicit user play/pause intent. Sustained
loss of an established presentation clock is still terminal because the
player does not yet replace a failed physical stream after route loss,
Bluetooth reconnect, sleep/wake, or service interruption. Ordinary default-
route switching remains cubeb and the sound service's responsibility.
Volume and mute now apply at the output boundary without changing audio-clock
progression, and `MediaSession` exposes the active clock, PCM queue, submitted
and presented frames, and underrun count through a typed low-rate snapshot.
The visible Player summary currently renders the clock, backend, PCM queue,
and underruns. Volume now persists while mute remains session-lifetime state.
It still lacks click-free gain ramps and a general diagnostics view. WSLg
system-cubeb output and its advancing clock are validated; native
PulseAudio/PipeWire-Pulse switching and
recovery and acoustic output, physical speaker-to-display A/V measurement, and
live macOS default-route movement remain unvalidated. macOS AudioUnit sink and
production playback checks pass on the available Apple M2 host, where playback
is user-confirmed audible; macOS packaging remains separate.

### Expanded subtitle features

Embedded subtitle discovery, selection, text/ASS rendering, embedded fonts, and
FFmpeg-decoded bitmap composition are integrated. Deferred work includes
external sidecar discovery and downloads, Jellyfin/server subtitle APIs, two
simultaneous tracks, user font and delay settings, forced-only policy,
control-overlay avoidance, non-square-pixel ASS script geometry, independent
authored/custom mixing for each libass color subgroup, configurable
outline/shadow thickness, and exact VSFilter color behavior. Global
text/background/edge color and opacity, size, vertical position, and overall
opacity are implemented. Seeking deliberately does not scan or reread subtitle
history; an already-active cue may remain absent until the next naturally
decoded update.

Cubeb's WASAPI, AudioUnit, and Pulse-family backends can follow a null-device
stream through ordinary system-default routing, but they do not expose one
portable stream-specific success notification or guarantee gapless delivery
of audio queued to the old endpoint. SunPlayer opens cubeb's default route and
keeps one output epoch for one cubeb stream while cubeb and the sound service perform ordinary
route migration, as decided by ADR 0016.

Application-level recreation after a cubeb error remains deferred. That path
will replace only the audio stream, start and re-anchor a new output epoch from
the last confident media position, and preserve the single demux/video
pipeline. A no-progress watchdog is added only if real-device tests demonstrate
a wedge without an error. See the original Cubeb recovery note and the later
display/audio migration reconciliation.

The current seek implementation reopens and reprobes a local file for each
restart. A future persistent-context optimization requires an explicit
demux/decoder ownership barrier, stale-packet discard, and codec flush; it must
not be introduced as an ad hoc command into the current bounded queues.

The local-file operation uses FFmpeg's interrupt callback and stop-aware
bounded channels. Cancel and replacement invalidate UI state immediately
without joining the worker; only the latest pending open is retained. A
mounted filesystem blocked uninterruptibly inside the kernel can still stall
final shutdown. Helper-process containment remains the intended stronger
boundary for unreliable network filesystems.

The deterministic session scenarios reach real FFmpeg decode, fill the
production frame mailbox, and now prove bounded playback reaches end of stream
without any presentation consumer. A registered actual-process audio-first
scenario also requires two distinct frames to traverse the production
QRhi/libplacebo swapchain while the real Cubeb clock advances. Command-driven
actual-process play/pause/seek/error scenarios remain missing. Direct router
saturation/cancellation tests exist, but no real media fixture deliberately
exhausts the startup packet budget with pathological stream interleave.

### Wayland WCG SDR precision and physical validation

Display-primary SDR is implemented independently of HDR (ADR 0032). The native
Qt 6.10 baseline selects XRGB8888. Dedicated 10-bit SDR selection is not exposed
by QRhi and is deferred; do not claim 10-bit output. GPU captures verify
encoding and native traces verify accepted declarations, not physical monitor
calibration or live multi-monitor movement. Those measurements remain pending.

### Media test timing sensitivity observed during WCG validation

The WCG native run intermittently fails the untouched
`MediaSessionTest::interFrameSeekPublishesRequestedFrame` assertion at
`tst_MediaSession.cpp:1439`: waiting for `Ready` can finish before `seeking`
clears. A serial rerun passed, but a complete serial run reproduced it. The
parallel run concurrent with compilation also hit decoder cancellation and
application playback-smoke timing failures; both passed serially. Investigate
completion-state synchronization in a playback/test-focused change rather
than expanding the WCG implementation. See its delivery plan for evidence.

### Native mastering-capable Wayland acceptance

The optional-mastering HDR regression is fixed and native PQ/XR30 works on the
baseline compositor without mastering support (ADR 0033). Its supported branch
retains policy/volume tests but requires a different compositor for native
request/readiness validation. The short native HDR fixture run has no automated
smoke completion marker; physical luminance and monitor-movement validation
also remain pending. Do not confuse these evidence gaps with absent HDR support.


## Native desktop media controls: remaining host evidence

All three adapters are implemented; Windows/macOS SDK builds and real native
media-key, shell, minimized, competing-player and callback/window lifecycle
checks remain unverified on the Linux development host. Linux isolated-bus
coverage does not establish GNOME/KDE arbitration, daemon restart recovery or
long-buffering shell-slider behavior. MPRIS currently corrects position on
hold/resume and logical jumps; periodic held-position correction is deferred
unless native observation demonstrates a product need. See the
[native-controls delivery plan](plans/cross-cutting/2026-10-17-native-media-controls.md).

## Hosted Windows FFmpeg decoder test exits without diagnostics

During v1.4.0 and v1.4.1 delivery, `ffmpeg-media-decoder` sometimes exited in
about two seconds without Qt Test output on hosted Windows. The v1.4.1 release
Windows job passed all 31 deterministic tests unchanged while regular CI's
first attempt failed only that decoder test; an unchanged failed-job rerun
passed tests and packaging. The cause is unclassified;
investigate its process exit/diagnostics in a media-test-focused change. This
UI/updater change adds no automatic retries, timeout changes or decoder fixes.
See [the follow-up delivery evidence](plans/cross-cutting/2026-10-17-update-preferences-and-idle-controls.md).

### Media-session seek regression timing

During the Jellyfin gallery follow-up, `interFrameSeekPublishesRequestedFrame`
failed once at its immediate `!session.seeking()` assertion after waiting for
`Ready`; the full unmodified media-session test passed on rerun. The test assumes
those observations settle together. Investigate that test/notification ordering
separately rather than broadening the gallery change. No playback defect was
established by this isolated failure.

### Qt touchpad scrolling limitation

The user confirmed overscroll works after restoring Jellyfin's Qt defaults and
that an untouched stock Qt window feels equally stiff. They also observed no
inertia in Chrome and chose standard Qt behavior. No SunPlayer-specific scroll
regression was established. Keep defaults; no Qt patch, sensitivity override,
custom physics or device-specific bounds policy is planned. Upstream
QTBUG-149567 fixes a rounded-pixel touchpad stutter trigger present in the trace;
it does not implement release inertia. Track that through normal dependency
maintenance, not application workarounds. See the
[Jellyfin research follow-up](research/2026-10-18-jellyfin-client.md).

### Open/Jellyfin mouse-history transitions

The 2026-10-18 scope audit found that reopening Jellyfin after leaving via
logical Up retains prior browse history; mouse Back then traverses old browse
locations rather than immediately returning to Open video. Open transitions
currently use a retained-visit boolean, not entries in browser history. Keep
logical Up separate; fix/test this history edge separately from the Windows
palette/network regression.

### QtKeychain build-configuration cleanup

The user deferred both restricting pre-project QtKeychain Qt-prefix discovery
to macOS and removing the dormant Windows QtKeychain triplet block. Windows
uses PasswordVault, so both Windows-specific remnants are unnecessary; editing
the triplet can invalidate unrelated dependency cache identities. Keep both
unchanged until separately requested. Retain the low-volume persistence logs.

### Remaining Qt appearance/display follow-up

Track the Linux portal dark-request limitation, touchpad upstream fix and
Windows HDR/display-selection issue in the
[Qt issue index](research/2026-10-18-qt-issues.md). The [December pin](research/2026-12-18-dependency-upgrades.md)
includes the DXGI mixed-DPI correction; hybrid adapters and physical
monitor moves remain unverified. The approved CSD hover-scope fix and Windows browser scrollbar
palette workaround are implemented in the
[UI delivery plan](plans/ui/2026-10-18-hover-and-scrollbar.md); installed Windows
contrast acceptance remains manual.
