# Graphics and display subsystem plan

## Objective

Turn the current Windows HDR presentation playground into the shared
presentation boundary for decoded video, while preserving explicit color
contracts, one-device composition, demand-driven rendering, and observable
fallback behavior.

The device, producer, target-interop, and generic active-viewport seams now
wrap the retained HDR Lab. The first libplacebo producer and direct D3D11
target are implemented and still precede playback.

## Completed foundation

The current prototype establishes:

* [x] Application-owned D3D11 QRhi and visible swapchain.
* [x] Qt Quick redirected into an application-owned RGBA16F texture.
* [x] Final fullscreen QRhi composition pass.
* [x] Extended-linear sRGB/scRGB presentation with SDR fallback.
* [x] Initial combined QRhi, Qt screen, and Windows Advanced Color state.
* [x] Initial center-screen window movement and display-mode invalidation.
* [x] Live Windows SDR-white/minimum/maximum updates through WinRT
  `AdvancedColorInfoChanged`, with QRhi swapchain HDR information as fallback.
* [x] Material display-target changes invalidate display-dependent video
  surfaces, so a detected target change rerenders paused content.
* [x] Remove the redundant display-target revision and native-screen-driven
  swapchain churn; compare the complete semantic target and recreate
  presentation resources only when their contract changes.
* [ ] Treat topology, hotplug, sleep/wake, and movement events as latest-state
  reprobe hints and add deterministic semantic reconciliation tests.
* [x] Demand-driven render scheduling with explicit animation.
* [x] Resize, surface destruction, swapchain invalidation, and bounded
  device-loss recovery.
* [x] Basic presentation diagnostics and manual reprobe.
* [x] Procedural HDR pattern for presentation testing.
* [ ] Recorded manual runtime validation across the supported Windows display
  scenarios.
* [x] Automated presentation-policy and video-surface-state tests.
* [x] Analytic D3D11 producer/compositor readback smoke test.
* [ ] Renderer image corpus and cross-backend GPU tests.

## Milestone 1: explicit video surface and narrow compositor

Move the diagnostic pattern through the future video boundary without
introducing FFmpeg or libplacebo yet.

### Work

* [x] Define the minimal display-targeted surface description alongside its
  first producer and consumer.
* [x] Create an offscreen RGBA16F video render target on the engine QRhi.
* [x] Render the existing diagnostic pattern into that target.
* [x] Bind the video and Qt Quick textures in the final compositor.
* [x] Reduce the final compositor to layer geometry, alpha composition, and
  swapchain encoding.
* [x] Remove source tone mapping and pattern generation from the final shader.
* [x] Track graphics-device lifetime and the semantic display values needed to
  invalidate a rendered surface; native display and swapchain identities are
  deliberately absent from the reuse key.
* [x] Preserve valid texture ownership through resize, swapchain recreation,
  and device recreation.
* [x] Report the active video-surface format and producer in diagnostics.
* [x] Add focused tests for surface-description and invalidation logic where
  it can be kept independent of QRhi.

### Acceptance

* The playground looks and behaves the same in SDR and extended-linear output.
* The final compositor no longer interprets source HDR metadata or tone maps
  source content.
* The diagnostic surface has one explicit, documented color and luminance
  contract.
* Swapchain-only recreation does not unnecessarily recreate display-independent
  resources.
* Display-dependent surfaces are rerendered after a target display change.
* Device loss cannot leave a surface from the old QRhi generation bound.

The implementation and pure-state coverage are complete. Build and CTest
verification pass. Visual equivalence in SDR and extended-linear modes remains
part of the recorded manual Windows presentation matrix; the application was
also launched successfully in an automated four-second startup liveness smoke,
but that does not assert visual or color correctness.

## Milestone 2: shared graphics and video-rendering seams

Establish the boundaries already required by the supported rendering backends
before the first libplacebo implementation fixes D3D11 assumptions into shared
code.

### Work

* [x] Extract a factory-selected graphics-device domain from direct D3D11
  startup and ownership.
* [x] Define the rendered-video producer lifecycle, invalidation, successful
  completion, and composition-texture contract.
* [x] Route the diagnostic producer through that contract without changing its
  output.
* [x] Define result-bearing target provisioning, producer access, composition
  preparation, submission acceptance/abort, and texture-revision contracts.
* [x] Implement the direct QRhi target and output-path diagnostic schema.
* [x] Implement native D3D11 libplacebo target selection with direct sharing.
* [ ] Add same-device GPU-copy and explicit CPU target fallbacks when a real
  unsupported-direct-path case requires them.
* [x] Keep D3D11, Vulkan, Metal, IOSurface, queue, semaphore, and decoder-native
  types inside backend implementations.
* [x] Preserve deterministic teardown and device-generation invalidation.

### Acceptance

* The current diagnostic output and demand-driven behavior remain unchanged.
* The presentation engine depends on shared contracts rather than constructing
  the D3D11 implementation directly.
* Backend selection, synchronization mode, known copies/transfers, and fallback
  reasons are queryable without native types for each implemented target.
* Tests cover accepted submissions with committed and discarded rendered
  states, invalidation, target resizing, and backend target state at the
  strongest practical boundary.

The shared source/producer lifecycle, direct QRhi target, and optional
composition layer are implemented. The Windows build, focused CTest targets,
real D3D11 capture, and hidden startup smoke pass. Tests drive the diagnostic
source and producer through shared interfaces, verify direct-target diagnostics
with no copies, exercise committed and discarded render states after accepted
submissions, resize and rebind the native texture, verify UI-only composition
without sampling video, and load the pinned libplacebo dependency. Native
libplacebo direct interop is now covered in milestone 3; actual fallback
selection remains open.

## Milestone 3: libplacebo renderer

Replace the temporary producer with a persistent libplacebo renderer.

### Work

* [x] Add the versioned D3D11-only libplacebo dependency and verify its
  installed feature configuration and public-API lifecycle.
* [x] Implement and validate the Windows D3D11 target bridge against the
  application-owned graphics-device domain.
* [x] Create persistent libplacebo log, GPU, and renderer objects.
* [x] Render known sRGB and BT.2020/PQ software-backed images into the video
  surface.
* [x] Express active reference white and target headroom for relative SDR and
  analytic static PQ through libplacebo's 203-nit coordinate; normalize mapped
  light with the shared affine PRE_OUTPUT conversion (ADR 0039).
* [x] Reuse the renderer across size, source, and display changes.
* [ ] Explicitly pin the shared headroom-selected operator/perceptual,
  inverse-mapping-off, peak-detection-off, and RGBA16F-dithering-off renderer
  policy; reset
  source-temporal state at playback discontinuities without recreating the
  renderer.
* [x] Expose backend, render target, zero-copy, synchronization, and failure
  diagnostics.
* [x] Keep the animated diagnostic input at a persistent source-frame size
  independent of the viewport, report its CPU upload separately from output
  copies, and exercise sustained submission without a universal timing gate.
* [ ] Add render timing diagnostics.
* [ ] Record image-test fixtures for SDR, HDR-to-HDR, and HDR-to-SDR behavior.

### Acceptance

* libplacebo, not the final compositor, performs video color processing.
* A known input produces repeatable output in SDR and extended-linear modes.
* The normal test path does not perform an accidental GPU-to-CPU round trip.
  Its one intentional software-frame CPU-to-GPU upload is reported separately
  from output-target copies.
* Unsupported output-target interop produces an explicit same-device GPU-copy
  or CPU-round-trip fallback; software-frame upload remains a separate input
  path.

The direct D3D11 approach and reference-white normalization are verified
against the pinned library and Qt versions. Completion of the broader renderer
milestone still requires a maintained image corpus, render timing, and
realization of non-direct target paths if supported hardware requires them.
The shared reference-white-relative target is accepted for normal PQ and
mapped-Dolby playback. HLG remains functional but its coupling to libplacebo's
physical OOTF peak is tracked as a validation limit in
[the video-rendering plan](../video-rendering/PLAN.md). Supported source-authored
HDR10+ OOTFs select ST 2094-40 at both SDR and HDR targets. Otherwise generic
mapping selects BT.2446A at H=1 and spline at H>1 (ADR 0039).

## Milestone 4: first decoded video frame

Feed one FFmpeg-decoded software frame through libplacebo and keep it displayed
without a playback clock. This proves the required software path; normal
playback should prefer the later platform hardware importer when available.

### Work

* [x] Accept a local file selected by the application shell.
* [x] Prove local open/probe through FFmpeg against a pinned headless fixture.
* [x] Select the default video stream and decode its first displayable frame in
  the headless integration boundary.
* [x] Retain explicit time base, effective sample aspect ratio, frame identity,
  geometry, storage, signal diagnostics, and exact side data.
* [x] Map or upload a software `AVFrame` through the production libplacebo
  boundary.
* [x] Preserve the decoded frame so target-only changes can rerender it without
  another input upload.
* [x] Retain the final FFmpeg frame as source-color truth and leave
  interpretation to FFmpeg/libplacebo.
* [x] Apply decoded sample aspect ratio to an aspect-preserving content
  rectangle.
* [ ] Capture-validate general display-matrix orientation.
* [x] Surface loading and decode errors without terminating the UI.
* [ ] Display source pixel format, dimensions, color metadata, decode path,
  render path, and copies in diagnostics.

### Acceptance

* A supported local SDR or HDR file plays video continuously.
* The UI remains responsive while the file is opened and decoded.
* Moving the paused frame to another display rerenders it for the new target.
* Unsupported media produces a clear error and leaves the presentation shell
  usable.

Generation-scoped seeking and position-preserving graphics recovery are now
implemented by the playback/media subsystems. Audio remains a later milestone.
The first Windows hardware path is milestone 5.

## Milestone 5: Windows hardware decode and safe input import

Prefer the native decoder path without changing the decoded-frame, source,
libplacebo producer, or compositor contracts.

### Work

* [x] Create the Windows D3D11 device with video support and import that exact
  device/context into QRhi and libplacebo.
* [x] Give FFmpeg a referenced D3D11VA hardware-device context; decoder
  surfaces are copy sources and do not require shader-resource binding.
* [x] Enable D3D11 multithread protection and serialize FFmpeg device callbacks
  with QRhi/libplacebo GPU resource and command phases.
* [x] Negotiate decoder hardware formats through FFmpeg's public codec
  configuration API.
* [x] Retain the hardware `AVFrame`, device generation, texture array, and
  slice at the decoded-frame boundary.
* [x] Wrap NV12, P010, P012, and P016 D3D11 plane views for libplacebo with
  explicit effective depth and storage shift. Use a cached exact-size
  same-device copy instead of sampling padded decoder textures directly.
* [x] Retry the decode operation in software after a configured hardware
  failure before the first published frame and expose the fallback reason.
* [x] Retry once in software when a decoded hardware surface cannot be
  imported, without making that policy part of the native importer.
* [x] Capture logical position, supersede old-generation decode/frame state,
  and re-decode current media after graphics-device recreation against the
  replacement capability, including software-backed pipelines.
* [x] Prove real H.264/NV12 and Main10 HEVC/P010 D3D11VA safe import against
  pinned fixtures, including 2× four-edge and nonzero-crop software-decode
  agreement.
* [ ] Capture P012/P016 and real device-loss behavior.
* [ ] Measure decoder/render contention during long continuous playback.

### Acceptance

The real H.264 scenario returns D3D11 storage belonging to the active graphics
generation, renders through the production libplacebo target, reports zero
input CPU transfers and one GPU copy, and agrees with software decode across
the output border within declared floating-point tolerances. The unsupported FFV1 hardware path falls
back to software with an explicit reason.

## Backend realization

The first slice defines the known shared contracts; later platform work
exercises and refines them from evidence without changing their semantic
responsibilities.

* [x] Implement Apple-Silicon macOS QRhi Metal presentation, relative AppKit
  EDR-headroom observation, semantic display reconciliation, direct
  Metal/MoltenVK target interop, and VideoToolbox NV12/P010 import. Physical
  current headroom above `1.0`, unlike-display movement, and live HDR/SDR
  switching still require suitable native hardware.
* [x] Implement native Wayland Linux Vulkan presentation, unmanaged piecewise-
  sRGB fallback, SunPlayer-owned version-2 managed descriptions, preferred-
  target observation, gamma-2.2 SDR/WCG on SDR outputs and BT.2020/PQ on HDR
  outputs, with queued declaration/buffer-format changes and independent
  bounded native fallback. X11 and XWayland are unsupported.
* [x] Add exact-render-node VAAPI negotiation and libplacebo DRM PRIME import,
  with bounded native-frame retirement and shared software fallback. Native
  Intel NV12/P010 and turnover/seek pass; AMD execution and device-loss
  injection remain validation gaps.
* [ ] Complete the physical managed-HDR matrix on additional capable
  compositor/GPU/display combinations.
* [ ] Validate backend-neutral orientation, texture, synchronization, and
  device-generation contracts.
* [ ] Measure native import feasibility and costs before promising zero-copy
  behavior on each platform.

## Validation matrix

For each implemented milestone, validate at least:

| Scenario | Expected behavior |
| --- | --- |
| Unmanaged SDR output | Exact piecewise-sRGB encoding and no HDR headroom claims |
| Managed SDR output | Exact `encoded = linear^(1/2.2)` encoding matching the `gamma22` surface declaration |
| HDR output | Extended-linear presentation on Windows/macOS or BT.2020/PQ on managed Wayland, with correct reference-white placement |
| HDR disabled on capable Wayland output | SDR/WCG encoding and a headroom-one mapping target |
| Move between unlike Wayland displays | Targeted content rerenders; only a format change recreates the swapchain, preserving the window, native surface and device |
| DPI or window resize | UI and video geometry remain aligned |
| Animation disabled | No continuous presentation loop |
| Swapchain out of date | Resize/retry without stale render-pass resources |
| Device loss | Old-generation resources are destroyed before bounded recovery |

Performance, power, and copy-path measurement become required once decoded
frames and libplacebo exist.

## October 2026: managed Wayland WCG SDR

* [x] Separate explicit display-primary SDR from HDR capability gating.
* [x] Convert signed linear composition once into declared output primaries.
* [x] Reuse async description preparation and bounded managed-sRGB fallback.
* [x] Cover D65/D50 CAT16, FP16/UNORM8, UI/subtitles and retained input changes.

See the [delivery plan](../../plans/graphics/2026-10-17-wayland-wcg-sdr.md).

* [x] Restore managed HDR when optional mastering metadata is absent; require
  explicit zero-black PQ luminances, keep tighter metadata where supported
  (ADR 0033). Native PQ/XR30 presentation is accepted and user-observed HDR;
  both capability variants are regression-tested.

## December 2026: presentation maintenance

* [x] Bound Wayland HDR pixels and optional mastering luminance from the same
  quantized target; require pass-through on QRhi's first HDR10 format.
* [x] Restore explicit sRGB/EDR Metal layer state on presentation.
* [ ] Validate mixed-DPI Windows HDR, Metal transitions, Qt 6.10.2 and 6.12
  Wayland presentation, and perceptual output with/without mastering support.
  Check the actual SDR pair when HDR is rejected for missing pass-through.

Track evidence in the [session plan](../../plans/cross-cutting/2026-12-18-dependency-upgrades.md).

## October 2026: unified color mapping and native encoding

* [x] Replace macOS P3/BT.709 guessing with active RGB matrix profile
  characterization through LittleCMS, retaining ColorSync calibration ownership.
* [ ] Validate live profile changes and external-display gamut behavior physically.

See the [profile-gamut delivery plan](../../plans/video-rendering/2026-10-25-macos-profile-gamut.md).

[ADR 0039](../../decisions/0039-unify-color-mapping-and-native-encoding.md)
supersedes the earlier stable-PQ-on-SDR and scale-only normalization policies.
One shared target drives mapping; signed linear composition precedes the final
native encoding. Linux retains WCG SDR, while Windows/macOS keep existing Qt
output eligibility.

The [delivery plan](../../plans/video-rendering/2026-10-21-color-pipeline-simplification.md)
records the Linux build, 41 passing CTests, offscreen GPU oracles, hidden native
declaration tests, AppImage smoke and the user's observation that black levels
appear fixed. Complete engine buffer/declaration transitions, physical monitor
movement, Windows/macOS execution and physical calibration remain unverified.
