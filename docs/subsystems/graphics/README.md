# Graphics and display subsystem

## Status

The repository contains working Windows D3D11, Apple-Silicon macOS Metal, and
native-Wayland Vulkan presentation paths. They share the application-owned
QRhi, redirected Qt Quick, final-compositor, video-target, presentation, and
recovery model.

The production decoded-frame/render boundary is wired into the Player and
capture-tested headlessly. Software `AVFrame` planes upload through
libplacebo; on Windows, supported H.264 input decodes into a retained D3D11VA
texture slice, copies once into an exact-size texture on the same device, and
maps that texture into libplacebo without an input CPU transfer. On macOS,
VideoToolbox NV12/P010 `CVPixelBuffer` planes become
same-device Metal texture views and remain retained until GPU consumption
completes.
HDR Lab still uses the analytic libplacebo producer by default, with the
retained procedural QRhi producer available only for diagnostic A/B
comparison. Continuous decoding, subtitles, and playback scheduling are
integrated across platforms. Linux can decode through VAAPI on the DRM render
node identified by the selected Vulkan adapter, then import DRM PRIME planes
through libplacebo without a known input pixel transfer or GPU copy. Native
Intel Arrow Lake NV12/P010 imports and decode-vs-software captures pass on the
native host; AMD execution and asynchronous lifetime stress remain unverified.

The currently accepted implementation is deliberately narrower than the
cross-platform target:

| Area | Current state |
| --- | --- |
| Operating system | Windows, Apple-Silicon macOS, and native-Wayland Linux |
| Graphics domain | Factory-selected D3D11, Metal/MoltenVK, or Vulkan implementation owning QRhi, libplacebo state, execution synchronization, diagnostics, and device generation |
| Presentation | Windows extended-linear sRGB/scRGB or SDR; macOS extended-linear sRGB EDR or explicitly tagged sRGB SDR; Linux unmanaged piecewise-sRGB SDR, managed gamma-2.2 SDR, or managed 10-bit BT.2020/PQ HDR |
| Qt Quick | Redirected into an application-owned full-window RGBA16F texture with matching depth/stencil |
| Video | Shared QRhi diagnostic, analytic libplacebo, or FFmpeg-frame libplacebo producer → direct target → display-targeted RGBA16F surface |
| Display telemetry | Shared Qt/QRhi state plus Windows Advanced Color, macOS AppKit relative EDR headroom, and Wayland preferred surface descriptions |
| Rendering cadence | Demand-driven, continuous only while the pattern or UI animates |

The active work required to turn this foundation into a real player boundary is
tracked in [PLAN.md](PLAN.md). Known limitations are also collected in
[../../DEFERRED.md](../../DEFERRED.md).

## Composed Wayland color volume

Managed PQ uses perceptual intent and BT.2020/PQ with explicit `(0,10000,203)`
luminances. For resolved headroom H (bounded by `10000/203`), the final
composition peak is `round(203 * H)` nits. After blending video, subtitles and
UI and converting to BT.2020, clamp each linear component to `[0, peak/203]`
before PQ encoding. This includes unmapped HDR Lab patterns. Overshoots from
black normalization or saturated highlights can clip at this boundary.

If `set_mastering_display_primaries` is advertised, set only mastering
luminance `(0, peak)`; omitted mastering primaries inherit BT.2020. Otherwise
omit both requests and retain the full primary volume. The pixel bound is
the same either way. Preferred gamut and white point still inform rendering,
but cannot change the PQ declaration. For 600 nits at 150-nit desktop white,
H is 4 and the declared composition peak is 812 nits, not 600 or 10000.

One latest asynchronous description is prepared before visible frame submission
and applied immediately before its matching buffer. No render-loop roundtrip or
new swapchain is needed for volume changes. Rejection uses existing bounded SDR
fallback. See [ADR 0027](../../decisions/0027-separate-rendering-intent-from-headroom.md)
and its [optional-mastering amendment](../../decisions/0033-keep-wayland-hdr-mastering-optional.md),
with current target selection and normalization in
[ADR 0039](../../decisions/0039-unify-color-mapping-and-native-encoding.md).

## Responsibilities

The subsystem currently owns:

* Native presentation-window lifecycle.
* Factory-selected QRhi device-domain and presentation swapchain ownership.
* Backend graphics/decode execution synchronization and native frame import.
* Redirected Qt Quick rendering.
* The rendered-video surface, producer, and target-interop contracts plus the
  temporary diagnostic implementation.
* Final GPU composition and swapchain encoding.
* Display selection and HDR/SDR presentation-state observation.
* Render invalidation, resizing, surface loss, and bounded device recovery.
* Presentation diagnostics exposed to the HDR Lab page.

The future subsystem boundary also includes:

* A display-targeted video surface produced by libplacebo.
* Subtitle and diagnostic layers.
* VAAPI/DRM PRIME native input import hidden behind shared interfaces.
* Physical validation of managed-HDR output on additional native Wayland
  compositor/GPU/display combinations.

It does not own demuxing, decoding, media clocks, frame scheduling, audio, or
track selection.

## Current architecture

```text
PresentationWindow
    │ window, surface, input, and UpdateRequest events
    ├── VideoViewportState ← AppShell / active QML page
    ▼
RhiPresentationEngine
    ├── GraphicsDeviceDomain
    │       ├── D3D11 backend
    │       │       ├── video-capable native device + execution guard
    │       │       ├── imported QRhi and same-device libplacebo GPU
    │       │       └── FFmpeg D3D11VA context + native frame importer
    │       ├── Metal backend
    │       │       ├── QRhi-owned Metal device and command queue
    │       │       ├── same-device libplacebo Vulkan GPU over MoltenVK
    │       │       ├── shared-event target synchronization
    │       │       └── FFmpeg VideoToolbox context + native plane importer
    │       └── Vulkan backend
    │               ├── QRhi-owned Vulkan 1.3 device and graphics queue
    │               ├── borrowed libplacebo Vulkan GPU
    │               ├── shared queue execution guard
    │               └── exact-render-node VAAPI context + DRM PRIME importer
    ├── QRhi swapchain
    ├── QuickUiLayer
    │       └── QQuickRenderControl → full-window RGBA16F color + depth/stencil target
    ├── PresentationOutputState
    │       ├── QScreen metrics
    │       ├── QRhiSwapChainHdrInfo
    │       └── optional platform display provider
    ├── DiagnosticVideoSource
    │       └── content state + cadence
    │               ├── DiagnosticVideoProducer
    │               │       └── QRhi pattern → QrhiVideoTarget
    │               └── LibplaceboDiagnosticVideoProducer
    │                       └── sRGB or BT.2020/PQ RGBA32F
    │                           → backend libplacebo video target
    │                           → shared RGBA16F video surface
    └── HdrCompositor
            ├── display-targeted video surface or empty-layer binding
            ├── redirected Qt Quick texture
            └── layer composition + extended-linear, PQ, or SDR encoding
```

QRhi, libplacebo rendering, and presentation run on the GUI thread. FFmpeg
demux/decode runs on media workers. Each graphics domain serializes native
device/queue access with the engine's QRhi and libplacebo resource and command
phases. The D3D11 backend additionally enables native multithread protection;
the Vulkan backend lets libplacebo's queue callbacks share one recursive guard
with the presentation execution scope. Device-independent source selection,
geometry, and display policy remain outside the native execution scope.

### Component map

| Component | Current role |
| --- | --- |
| `PresentationWindow` | Owns presentation-facing state, forwards supported input to the redirected Quick window, and translates native window events into engine invalidation or teardown. |
| `VideoViewportState` | Carries the active QML page's root-logical video rectangle and visibility into presentation code without exposing page types. |
| `GraphicsBackendFactory` | Selects Qt Quick API, window surface type, and graphics-device implementation without exposing native types to application or presentation code. |
| `GraphicsDeviceDomain` | Owns the native device, QRhi, same-device libplacebo and FFmpeg hardware contexts, execution synchronization, device generation, backend/adapter diagnostics, target/importer selection, and native teardown. |
| `RhiPresentationEngine` | Owns the swapchain, render-pass lifecycle, frame scheduling, output verification, and device recovery around a graphics domain. |
| `QuickUiLayer` | Creates a `QQuickRenderControl` scene on the engine's QRhi and renders it into a transparent RGBA16F texture. |
| `RenderedVideoSource` | Device-independent content revision, cadence, invalidation, and producer-factory contract used by the engine. |
| `DiagnosticVideoSource` | Owns procedural-pattern controls, animation phase and cadence, and explicit QRhi or libplacebo diagnostic producer creation. |
| `RenderedVideoProducer` | Source-independent lifecycle, render, completion, and composition-texture contract used by the engine. |
| `VideoTargetInterop` | Owns the renderer-to-compositor texture boundary and reports output path, synchronization, copies, transfers, and fallback reason. |
| `DiagnosticVideoProducer` | Implements the producer contract with the temporary pattern pipeline and direct `QrhiVideoTarget`. |
| `LibplaceboDiagnosticVideoProducer` | Owns a persistent renderer and analytic RGBA32F upload texture; describes sRGB or BT.2020/PQ input and a linear BT.709 target to libplacebo. |
| `D3D11LibplaceboVideoTarget` | Wraps the QRhi-owned RGBA16F D3D11 texture as a `pl_tex` and brackets same-immediate-context work through QRhi external commands. |
| `D3D11LibplaceboFrameImporter` | Validates a retained D3D11VA texture/slice, copies its active rectangle into a cached exact-size same-device texture, and maps its NV12/P010/P012/P016 plane views into libplacebo. |
| `LinuxWaylandWindowContext` | Owns the window-scoped `QVulkanInstance`, inventories optional managed-color and decoration capabilities before native creation, follows the current surface's preferred description, transactionally applies managed SDR/HDR modes, and explicitly destroys the native surface before the instance. |
| `VulkanGraphicsDeviceDomain` | Lets QRhi own the Vulkan 1.3 device/queue, validates the selected device features, imports those handles into libplacebo, and owns their shared queue guard and diagnostics. |
| `VulkanLibplaceboVideoTarget` | Wraps a QRhi-owned RGBA16F Vulkan image for libplacebo, transfers layout knowledge back to QRhi, and preserves same-queue producer-to-sampler order without an output copy. |
| `RenderedVideoSurfaceState` | Pure description and device/display/content reuse key for a completed display-targeted surface. It does not own a native texture. |
| `HdrCompositor` | Places an optional already processed video surface, converts and blends the flattened UI layer, applies presentation scaling, and encodes the swapchain. It owns a valid fallback binding for UI-only frames and has no source peak, transfer, metadata, or tone-mapping inputs. |
| `PresentationOutputState` | Combines screen metrics, operating-system display state, and the successfully created swapchain's properties into one QML-facing presentation snapshot. |
| `DisplayStateProvider` | Narrow platform adapter for dynamic display color information. Windows uses WinRT Advanced Color; macOS uses the active `NSScreen`'s current and potential relative EDR headroom; Linux uses color-management-v1 preferred surface descriptions. |
| `PresentationSettings` | Holds the current target-peak policy. It is not the eventual persistent player-settings model. |

## Ownership and execution model

`RhiPresentationEngine` owns one factory-selected `GraphicsDeviceDomain` for
one `PresentationWindow`. The domain owns QRhi and its monotonic device
generation. Qt Quick adopts that QRhi with
`QQuickGraphicsDevice::fromRhi()`. The redirected Quick scene, diagnostic
producer, final compositor, and visible swapchain therefore use the same native
graphics domain and the same underlying device required by each backend.

The Windows domain creates its D3D11 device with video support before media can open,
then imports its device and immediate context into QRhi and gives the same
device to libplacebo and FFmpeg. An immutable hardware-decode capability can be
snapshotted by a worker request without exposing D3D11 types. FFmpeg references
the device through its own `AVBufferRef`, while a published hardware
`DecodedVideoFrame` keeps the decoder pool and texture-array slice alive.

On Linux, `LinuxWaylandWindowContext` first owns the `QVulkanInstance` and
Qt-created native surface. QRhi selects and owns the Vulkan 1.3 physical-
device/logical-device/graphics-queue domain. SunPlayer verifies the selected
device's required feature set and imports the same native handles into
libplacebo as borrowed objects. It requests external-memory fd, dma-buf and
DRM modifier extensions and reports only the supported requested subset to
libplacebo. VAAPI is advertised only when libplacebo exposes dma-buf texture
import and `VK_EXT_physical_device_drm` identifies a matching character-device
render node. FFmpeg opens that explicit node; unavailable capability remains
software decode with a reason, without guessing a GPU.

The Linux importer uses libplacebo's FFmpeg mapper to export VAAPI as direct,
read-only DRM PRIME and import its separate planes. FFmpeg waits for decode
completion; libplacebo owns descriptor handling, modifiers and color metadata.
One retired mapping alongside the active mapping retains decoder surfaces
until every imported plane finishes GPU access. Replacement applies bounded
backpressure only if the prior retired mapping remains busy. Destruction drains
it before the libplacebo device disappears. Export/import incompatibility uses
the existing typed, one-shot software restart at the current logical position.
See [ADR 0031](../../decisions/0031-import-vaapi-through-libplacebo-drm-prime.md).

On macOS, QRhi owns the Metal device and command queue. Libplacebo creates a
Vulkan device over MoltenVK with `VK_EXT_metal_objects`; construction exports
that Vulkan device's `MTLDevice` and rejects the domain unless it is identical
to QRhi's device. FFmpeg receives a generation-scoped VideoToolbox capability.
The output target imports QRhi's exact RGBA16F `MTLTexture` into libplacebo.
A Vulkan timeline semaphore exported as an `MTLSharedEvent` orders QRhi Metal
access and libplacebo Vulkan writes entirely on the GPU. The initial hold is
deferred until a QRhi Metal command buffer can consume its wait, so a target
provisioned before `beginFrame()` can be replaced safely after a swapchain-
out-of-date retry. VideoToolbox imports
create R8/RG8 or R16/RG16 Metal plane views from retained NV12/P010
`CVPixelBuffer`s and release those native resources only after nonblocking
libplacebo completion polling says they are idle.

The Vulkan libplacebo target wraps one QRhi-owned RGBA16F image. A target-owned
timeline semaphore makes all earlier QRhi work available before libplacebo's
next write. Libplacebo holds the image in shader-read layout; one
synchronization2 same-layout image barrier recorded in QRhi's current command
buffer makes producer writes visible to fragment sampling and reconciles
QRhi's layout tracker with the deterministic shader-read handoff. Target
teardown waits for libplacebo GPU work before destroying the semaphore. There
is no normal output
copy or per-frame queue-idle wait.

The engine owns the final presentation loop rather than injecting rendering
into a Qt-owned onscreen scene graph. Qt Quick renders through
`QQuickRenderControl` into an application-provided texture render target with
a matching depth/stencil attachment, and the engine then performs the visible
swapchain pass. `fromRhiRenderTarget()` borrows that target as supplied, so the
color texture, depth/stencil buffer, target, and compatible render-pass
descriptor form one size/sample/lifetime group owned by `QuickUiLayer`.

The current destruction order is an invariant:

1. Destroy the compositor and swapchain resources that depend on the visible
   render-pass descriptor.
2. Destroy the active producer, its libplacebo renderer/input resources, and
   its surface resources.
3. Disconnect and destroy `QuickUiLayer`, allowing it to invalidate its scene
   and release QRhi resources.
4. Before device teardown, capture the media position, supersede the media
   session's active decode generation, and clear its published frame. Software
   frame storage itself remains generation-independent. Destroy the
   graphics-device domain and QRhi while holding the shared execution scope.
5. Once the replacement domain publishes its decode capability, re-decode
   superseded media work. A retained worker reference may keep an old native
   allocation alive temporarily, but stale completion cannot be published or
   imported.

On Linux, explicit outer teardown then destroys the native `QWindow` surface
while its `QVulkanInstance` remains alive. Qt can synchronously deliver native
events during both creation and destruction, so only the window's `Active`
lifecycle state forwards events into the engine.

The Quick render target and diagnostic video producer intentionally survive
swapchain-only recreation. Resizing the video target changes its composition
texture revision, which forces the compositor to bind the current native
texture before sampling it. Both layers are destroyed when the QRhi device is
rebuilt.

## Frame lifecycle

For a visible, non-empty window, one engine frame proceeds as follows:

1. Reuse the graphics domain created before media open; lazily create the
   redirected Quick scene.
2. Recreate the swapchain if an output change requested it.
3. Create or resize the swapchain.
4. Ensure the Quick RGBA16F color and depth/stencil target matches the
   swapchain pixel size.
5. Render the Quick scene if it is dirty. `QQuickRenderControl` uses its own
   offscreen QRhi frame, which completes before the visible frame begins. Page
   route and viewport bindings are therefore coherent for this engine frame.
6. Refresh the concrete producer when the stable active-source router reports
   a configuration change.
7. Map the active page's logical video viewport to an aligned physical-pixel
   rectangle and aspect-fit a known decoded display ratio inside it.
8. Ask the active source to prepare its device-independent state. If the
   viewport is visible and intersects the output, ensure the video
   producer's RGBA16F target matches it, rebinding the compositor if the
   composition texture revision changed. Otherwise bind the compositor's
   empty video layer.
9. Begin the swapchain frame, retrying an out-of-date swapchain after an
   explicit resize.
10. Rerender the video surface when its device, display, content, or size state
    changed, then prepare the target for composition.
11. Sample the optional video layer and UI texture in the final swapchain pass.
12. End the frame and either commit or discard the pending video result.
13. Request another frame only if the visible active source or Qt Quick wants
    one.

An outstanding `QWindow::requestUpdate()` is represented by `m_framePending`.
Synchronous invalidation during rendering is coalesced into a later request
rather than recursively entering the renderer.

The first exposed frame is rendered directly. This avoids competing Qt timer
and DXGI update paths before the first swapchain presentation establishes
normal update delivery.

## Render invalidation

A frame is requested when:

* The Qt Quick scene requests rendering or changes.
* The window size or device-pixel ratio changes.
* The active video viewport geometry or visibility changes.
* Presentation policy or the active source changes.
* Display state or successfully created backend state changes.
* Qt reports that the window changed screens.
* A swapchain or device recovery attempt is due.
* The procedural pattern is animated.

Display callbacks never mutate QRhi resources immediately. They mark
presentation state dirty and defer swapchain mutation to the next
engine-controlled render point.

## Surface, swapchain, and device recovery

The native surface and graphics device have different lifetimes:

* `SurfaceAboutToBeDestroyed` releases swapchain-dependent resources.
* A normal resize calls `createOrResize()` only when the surface pixel size
  changed, except when QRhi explicitly reports an out-of-date swapchain.
* A platform contract change recreates the swapchain when its required format
  changes. Managed Wayland selects SDR/WCG or HDR from the latest display
  observations and supported native encodings. Primaries-only changes preserve
  the swapchain; SDR/HDR format changes preserve the window, native surface
  and graphics device.
  On macOS, an actual screen change also re-runs QRhi Metal
  `createOrResize()` on the existing compatible swapchain because Qt's Cocoa
  backing-property propagation can replace the `CAMetalLayer` color-space
  declaration.
* The video texture survives swapchain-only teardown because it depends on the
  QRhi device, not the swapchain render-pass descriptor.
* Device loss tears down compositor, swapchain, diagnostic producer, Quick,
  and QRhi resources in ownership order. It captures the current position,
  supersedes every active media pipeline, clears the published frame, then
  re-decodes against the replacement graphics capability. This also prevents a
  software pipeline's later seeks from retaining stale capability state.
* Device recovery is bounded to eight attempts, spaced 250 milliseconds apart.
* An otherwise unexpected QRhi frame error triggers one complete rebuild. A
  second consecutive frame error stops presentation and publishes a typed
  `graphics.frame_submission_failed` error.
* Non-device-loss allocation, swapchain, compositor, diagnostic-video, and
  QRhi submission failures stop the current presentation generation and
  publish one typed application error. Decoded-video target/handoff failure
  remains a `MediaSession` error while the shared UI/compositor is healthy.
* Packaged QML/shaders, missing required native handles, impossible producer
  ownership, and synchronization overflow remain fail-fast programming or
  deployment invariants.
* Native Wayland/Vulkan startup prerequisites reached after a healthy Qt QPA
  connection use the controlled startup-error boundary. A platform plugin that
  never starts, or a dead display connection, can only log and exit nonzero;
  the process cannot display another window through the failed connection.

`RhiPresentationEngine` performs fallible startup only from `start()`, after
`PresentationWindow` has connected `terminalError`. The first terminal failure
stops timers and frame requests, and queued window-side teardown destroys the
failed engine outside its own signal stack. Native-surface destruction is still
forwarded during that suspended interval so swapchain resources cannot outlive
their platform surface. Retry creates a fresh generation; Restart, Report a
bug, and Quit are owned by the application window rather than the renderer.
Media decode/render exhaustion remains a `MediaSession` error and is not
duplicated as a graphics failure.

## Presentation and color model

### Sources of display state

Presentation state deliberately separates two kinds of truth:

* The active graphics path, reported after successful QRhi swapchain creation.
* Asynchronous operating-system and screen telemetry describing the selected
  display.

The final shader follows the successfully created swapchain format. It does not
switch encoding merely because operating-system HDR telemetry changed before
the swapchain was rebuilt.

`PresentationOutputState` combines:

* `QScreen` name, refresh rate, and window device-pixel ratio.
* `QRhiSwapChainHdrInfo` luminance behavior, SDR white, luminance limits, or
  current and potential component-value headroom.
* Windows `DisplayInformation::GetAdvancedColorInfo()` state: current HDR mode,
  SDR white, minimum luminance, and maximum luminance.
* macOS `NSScreen` current and potential extended-dynamic-range component
  values, expressed relative to current SDR white, plus an AppKit-confirmed
  profile-derived RGB target gamut and white point.
* Managed-Wayland preferred reference white, target luminance/headroom, and
  explicit target primaries with a preferred-primary-volume fallback.

Windows display updates arrive through `AdvancedColorInfoChanged`. A
`QWindow::screenChanged` event refreshes the cached window-bound observer and
marks output characteristics dirty.

macOS refreshes the active `NSScreen` on `QWindow::screenChanged`, expose,
`NSApplicationDidChangeScreenParametersNotification`, and
`NSScreenColorSpaceDidChangeNotification`. These callbacks publish
the latest semantic value; they do not mutate QRhi resources immediately. A
screen change additionally marks the Metal presentation surface dirty. At the
next render boundary, an unchanged swapchain format is reconfigured in place
so QRhi reapplies its extended-linear sRGB color space and EDR declaration;
video, Quick, compositor, and device resources remain intact.
[Earlier native screen-transition evidence](../../research/2026-08-02-qt-metal-edr-screen-transition.md)
predates the explicit SDR declaration below.

[ADR 0016](../../decisions/0016-reconcile-output-changes-semantically.md)
is implemented: native events trigger a latest-state refresh, semantic target
values invalidate target-dependent video, and the engine checks swapchain
format support at the next render boundary. It recreates the swapchain only
when the desired format differs, apart from the demonstrated macOS native
surface reconfiguration above. Stable display identities,
greatest-intersection selection, topology revisions, per-field confidence, and
a general asynchronous query pipeline are optional diagnostics rather than
correctness requirements.

### Swapchain selection

On Windows, the engine prefers `QRhiSwapChain::HDRExtendedSrgbLinear` whenever
the swapchain reports support and otherwise creates an SDR swapchain. Extended
linear sRGB is treated as the desktop HDR/extended-range working convention;
while Windows Advanced Color is active and the surface is tagged correctly,
the operating system performs the final calibrated mapping to the physical
display. HDR Advanced Color uses scene-referred scRGB with `1.0 = 80 nits`;
SDR Advanced Color/WCG FP16 is display-referred and maps working white to
`1.0`. With Advanced Color inactive, the SDR DirectX fallback is unmanaged and
assumes sRGB behavior.

On macOS, the engine selects `HDRExtendedSrgbLinear` when the active screen's
potential EDR headroom exceeds `1.0` and QRhi reports that format supported;
otherwise it selects SDR. EDR is display-referred extended-linear sRGB:
component value `1.0` is current SDR white, values above it request available
EDR headroom, and ColorSync owns the final display-profile conversion. SunPlayer
does not infer an absolute SDR-white luminance from the relative AppKit values
and does not add a second display ICC transform.

Before acquiring a drawable, SunPlayer compares the Metal content layer's
color space and EDR flag with the configured swapchain and repairs only
mismatches. SDR requires sRGB with EDR disabled; FP16 EDR requires extended
linear sRGB with EDR enabled, even at current headroom 1.
[Qt 6.12.1 Metal](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhimetal.mm#L6915-L6952)
sets both properties for HDR but does not restore SDR. [Cocoa backing
updates](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/cocoa/qnsview_drawing.mm#L208-L254)
can also replace the layer color space without a swapchain format change.
This declares the composed pixels, not the physical display profile; it
does not add wide-gamut SDR output.

Linux leaves Qt's requested Wayland color space unset. SunPlayer binds
`wp_color_manager_v1` at the highest supported version up to 2. The startup
`protocolVersion` is the bound version (0 if absent). Either version's
readiness and preferred-change events drive the same path. Replacing a
feedback request destroys its proxies, cancelling pending callbacks. Only
semantic display changes are published; no description identities are cached.

With the complete parametric/perceptual/sRGB/gamma-2.2 capability set, SunPlayer owns one
color-management surface and a ready managed-sRGB description. Without that
set, SunPlayer emits exact piecewise sRGB into an unmanaged assumed-sRGB surface.
Unmanaged windows do not track color surfaces, even on native recreation.

Explicit primaries and luminances additionally enable display-primary gamma-2.2
SDR independently of HDR support. Preferred target gamut drives the existing
libplacebo mapper with headroom one and the observed known/unknown target
minimum. The producer normalizes mapped black before composition. The final
compositor converts signed linear BT.709/D65 into the declared display basis using
libplacebo relative colorimetry (CAT16), then clamps and gamma encodes. UI and
subtitles share this final conversion. The declaration uses luminances
`(0, 80, 80)`; physical black, white and calibration remain compositor-owned.
Pending descriptions reuse the asynchronous HDR ownership path and become
active only before matching buffer presentation. Rejection falls back to the
canonical managed-sRGB description for that graphics generation. Qt selects
the SDR format; native baseline output is XRGB8888, not a claimed 10-bit mode.
See [ADR 0032](../../decisions/0032-support-display-primary-wayland-sdr.md).

Named BT.2020, PQ and explicit luminances additionally permit managed HDR
when the latest preferred display description reports usable HDR headroom.
Mastering support is optional: advertise the composed luminance bound
when available, otherwise use the full primary volume.
PQ primary luminances are explicitly `(0,10000,203)` to include zero black.
SunPlayer applies a ready BT.2020/PQ description to the existing `wl_surface`,
requires QRhi's `HDR10` and Vulkan pass-through for the **first** HDR10
format QRhi would choose, and emits the matching final encoding. Qt 6.10.2
through 6.11.0 accept A2B10G10R10 and A2R10G10B10 UNORM; from 6.11.1
the inspected backend accepts only A2B10G10R10. Use the runtime Qt version,
not the build host's version, and never combine capabilities of two formats.
Moving to an SDR output selects
display-primary gamma-2.2 SDR when supported, otherwise the canonical managed
sRGB description. Moving to HDR can select PQ again. The existing queued
render-safe transition changes the declaration and buffer format while
preserving the window, native surface and graphics device. The composition
target volume follows the resolved rendering target.

If HDR format validation, render-pass creation, swapchain creation, or later
resize fails without device loss, the queued render-safe path changes pending
surface state and the swapchain to managed display-primary gamma-2.2 SDR
when supported, otherwise the canonical managed-sRGB SDR tuple.
This is the requested SDR tuple; the HDR gate does not verify
[QRhi's SDR selection on unusual format lists](../../research/2026-12-18-presentation-contracts.md#qt-presentation-checks).
It prepares the SDR frame first and sends the description immediately before
present, so the first SDR buffer commit applies matching pixels and description
together without an intervening Qt event-loop turn.
PQ and explicit-primary SDR rejections are tracked independently for the
graphics-device generation. A new generation may retry each rejected path;
output movement alone does not retry a rejected path. Exceptional Qt native-
surface recreation reattaches the current declaration without changing the
logical policy. Ordinary SDR swapchain failures retry eight times on the
presentation timer. Present-incompatible domain recovery retains its attempt
count until a compatible swapchain is actually established.

Preferred luminance diagnostics remain the compositor-reported target. The
renderer trusts a lower reported maximum, while its separate fixed PQ source-
coordinate ceiling prevents values above `10000 / 203`. Those are distinct
facts, not compositor-specific reinterpretation.

Backend selection is platform-shaped:

* Windows selects Qt Quick D3D11 and a Direct3D window surface; the D3D11
  domain creates its native device before importing it into QRhi.
* Linux selects Qt Quick Vulkan and a Vulkan window surface; the window context
  creates the instance and QRhi owns the logical device imported by
  libplacebo.
* macOS selects Qt Quick Metal; QRhi owns presentation while libplacebo Vulkan
  over MoltenVK imports the same-device Metal target and VideoToolbox planes.
* Application, presentation, and video code consume the shared factory/domain
  contracts without D3D11, Metal, or Vulkan types.

The decision and fallback policy are recorded in
[ADR 0004](../../decisions/0004-cross-platform-graphics-domain-and-video-interop.md);
video-rendering responsibilities are described in
[../video-rendering/README.md](../video-rendering/README.md).

### Luminance convention

The diagnostic pattern and UI use SDR-white-relative values:

* A pattern value of `1.0` means SDR/reference white.
* In scene-referred scRGB, numerical `1.0` represents 80 nits.
* When the swapchain reports scene-referred behavior,
  `sdrScale = effective SDR white nits / 80`.
* With an absolute display maximum,
  `currentHeadroom = max(1, maximum nits / 80)`.
* The effective target expressed relative to SDR white is
  `max(1, currentHeadroom / sdrScale)`.
* Display-referred extended-linear output uses an SDR scale of `1.0`.
* Managed Wayland PQ output also uses an SDR scale of `1.0`; the final encode
  maps working `1.0` to PQ's 203-nit source-reference coordinate and the
  compositor anchors it to active output reference white. The final PQ source
  coordinate bounds effective rendering headroom at `10000 / 203`; lower
  compositor-declared targets remain lower.
* Unmanaged SDR output is clamped to `[0, 1]` and encoded with the exact sRGB
  transfer function. Managed Linux gamma-2.2 SDR uses
  `encoded = linear^(1/2.2)` for normalized non-negative values. These similar
  curves remain distinct because the final buffer encoding must match the
  declared Wayland transfer.

Values reported directly by Windows are preferred while Windows describes an
active HDR display. QRhi swapchain information provides the fallback and
describes non-Windows-style component headroom when absolute luminance is not
available.

On macOS, the effective target headroom is the current AppKit EDR component
value and the presentation scale remains `1.0`. Libplacebo therefore receives
`203 * currentHeadroom` in its virtual target units while surface value `1.0`
continues to mean current SDR white. Potential headroom selects whether the EDR
surface is worthwhile; it does not replace current headroom for tone mapping.

On managed Wayland, preferred reference and target luminance are compositor-
declared target values. Mutter currently publishes the PQ envelope maximum;
another compositor may publish a more output-specific maximum. SunPlayer trusts
the reported value without compositor-name policy. These target changes can
rerender video and can change the selected SDR/HDR encoding. Because this
presentation contract is display-referred, its values do not authorize
absolute physical HDR tone mapping.

### Rendered-video surface

`DiagnosticVideoSource` owns the pattern state, revision, animation cadence,
and HDR-Lab-only renderer selection. Both producers generate the same
grayscale, color-spectrum, stepped ramps, and separator bands. The QRhi
producer applies its temporary diagnostic tone mapper. The libplacebo producer
keeps a persistent 640×360 software-frame-style RGBA32F input and backing
buffer, uploads it as sRGB-encoded RGB for SDR or a fixed-reference
BT.2020/PQ signal with explicit HDR metadata, and applies libplacebo's real
color pipeline.
The upload is cached by the input-frame values it actually depends on, so a
target-only resize or display change reuses the source texture. The input size
is independent of the viewport; libplacebo performs scaling.
Both producers write one opaque, viewport-sized texture with the contract
recorded in
[ADR 0003](../../decisions/0003-display-targeted-video-surface.md):

* RGBA16F linear sRGB/BT.709 D65 with extended floating-point values.
  Transfer-source capability is enabled only by capture consumers such as the
  GPU integration test.
* Canonical top-left sampling coordinates.
* RGB `1.0` means the recorded SDR/reference-white luminance.
* Color processing and tone mapping for the effective display target are
  complete.

Platform display adapters observe native facts such as HDR enablement,
luminance capabilities, system SDR white, and a usable target gamut. Shared
presentation policy resolves one `VideoColorTarget`, reused by the rendered
surface. Native encoding is separate from video mapping. Generic mapping uses
BT.2446A at headroom H=1 and spline at H>1, retaining the supported source-authored
ST 2094-40 override and HDR Lab's explicit Clip control.

After mapping, the existing PRE_OUTPUT hook converts libplacebo's LINEAR output
x into working coordinates `q = (203*x - B)/(C - B)`. B is inferred target
black; C is the decoded PQ/Dolby reference preference R, supported Absolute PQ's
physical platform white W, or 203 for relative SDR/HLG and HDR Lab. The producer
validates B<C. Working black is zero and ordinary white is one; nominal peak
P=C*H becomes `(P-B)/(C-B)`. The final compositor does not repeat this
normalization.

The target preserves whether minimum luminance is known. A positive physical
minimum is converted by the same ratio as the target maximum. Numeric zero
requests libplacebo's nominal LINEAR 1000:1 contrast for an unknown minimum;
`PL_COLOR_HDR_BLACK` represents a known physical zero. This rule is shared by
SDR and HDR targets.

The analytic PQ diagnostic remains one fixed mastered signal. Analytic and
decoded inputs share the render context's coordinate rule; decoded playback
additionally supplies its source metadata policy. HLG retains the library's
virtual-target OOTF model, including at headroom one; physical-reference HLG
accuracy remains a validation limit. The full mapping contract and acceptance
limits are in [ADR 0039](../../decisions/0039-unify-color-mapping-and-native-encoding.md)
and [the video-rendering subsystem](../video-rendering/README.md).

The texture's BT.709 primaries define its extended-linear RGB coordinate basis,
not necessarily the usable target gamut. Windows Advanced Color supplies
validated native target primaries. macOS reads the active `NSScreen.colorSpace`
ICC data and uses LittleCMS to characterize native RGB/white with an unadapted
absolute-colorimetric XYZ transform. Only RGB matrix profiles are represented
by the shared triangle contract. Invalid or unsupported profiles publish an
unknown target; there is no P3/BT.709 capability guess. Existing screen/profile
notifications refresh the provider and semantic target changes invalidate video.
LittleCMS is used only for characterization, not pixel calibration. Managed Wayland
supplies explicit preferred target primaries or its primary color volume.
Unknown targets fall back to BT.709. The native macOS implementation and evidence
are recorded in the [delivery plan](../../plans/video-rendering/2026-10-25-macos-profile-gamut.md).
Wayland compositor/display behavior and physical validation remain open.

Target gamut mapping is separate from monitor calibration. The Windows
Advanced Color path relies on the OS to apply the active display profile once
to the complete tagged composition. SunPlayer does not apply display ICC inside
the video renderer. Application-managed display ICC is deferred and would
require a post-composition transform covering video, UI, and subtitles.

The final compositor does not know the source peak, pattern phase, tone-map
setting, source transfer function, or HDR metadata. It places the video layer,
blends the UI in linear SDR-white-relative space, applies `sdrScale` once, and
encodes extended-linear or SDR output. For managed Wayland HDR10 it converts
the complete linear-sRGB composition to linear BT.2020 and applies ST 2084
once; this is fixed presentation encoding rather than tone mapping. Primary
conversion uses libplacebo matrices. Transfer functions are generated from
libplacebo at build time and baked into the existing QRhi pass; there is no
additional render pass or runtime shader compiler.

An invisible or empty active viewport disables video production and
composition for that frame. The compositor retains a valid internal texture
binding but uses zero video geometry, leaving only its background and the
redirected UI.

The FFmpeg importer replaces the analytic upload input, not this consumer
contract or the libplacebo renderer. Effective source metadata can
describe SDR, HDR10/PQ, HLG, dynamic HDR, different primaries, ranges, chroma
locations, and bit depths. Supported forms will be normalized and rendered
upstream into the same surface; unsupported or ambiguous forms must produce
observable fallbacks. No actual media format is decoded by the diagnostic
producer.

### Qt Quick layer

Qt Quick renders a transparent, full-window RGBA16F texture through its normal
depth-assisted 2D scene-graph path. Because SunPlayer supplies a complete
`QRhiRenderTarget`, it also supplies the matching depth/stencil buffer rather
than expecting Qt to create an implicit attachment. The current final shader
treats the color texture's RGB as premultiplied sRGB-encoded UI:

1. Clamp alpha.
2. Recover straight encoded RGB when alpha is nonzero.
3. Decode sRGB to linear light.
4. Alpha-composite it over video in SDR-white-relative linear light.
5. Scale the complete composition into the active presentation convention.

Because Qt Quick flattens all UI into one texture before this conversion,
overlapping translucent QML content is not perfectly colorimetric. The current
interface is intentionally mostly opaque. This limitation must be measured
before investing in a more complex UI composition path.

## Input routing

`PresentationWindow` forwards mouse press, release, move, wheel, key press, and
key release events to the hidden `QQuickWindow`. The Quick root item is sized to
the logical presentation window and receives active focus.

Touch, tablet, input-method, accessibility, general QML drag targets, and richer
pointer semantics are not yet forwarded. One copy-only local file drop is
handled directly by the visible native window as an application media-open
command; it is not part of redirected scene input. Broader input routing will
need a deliberate player-shell boundary rather than continued one-event-at-a-
time growth.

## Diagnostics

The current HDR Lab page displays:

* Selected screen.
* Active QRhi backend and swapchain format.
* Device-pixel ratio and refresh rate.
* Scene-referred versus display-referred behavior.
* SDR white and UI scale.
* Preferred target volume or current/potential headroom.
* Whether an HDR or extended-range presentation format is active.
* Active graphics adapter.
* Active video-surface producer and color/format summary.
* Video output-target path, synchronization mode, known GPU copies and CPU
  transfers per video render, and fallback reason.

It also exposes a manual reprobe and controls for source peak, target peak,
tone mapping, and pattern animation. These controls validate presentation
behavior; they are not the planned player settings surface.

The HDR pattern peak is defined relative to the fixed 203-nit HDR reference
white. The target peak is defined relative to the active platform reference
white. This lets a display-target-only change preserve one source signal and
exercise real display mapping.

Render timings, device-loss history, and decoded-frame import diagnostics do
not exist yet.

## Accepted invariants

The current implementation establishes these project rules:

* The application owns the final swapchain and composition pass.
* Qt Quick, the final compositor, and the diagnostic video producer share the
  current QRhi device.
* Qt Quick is an offscreen layer, not the owner of final presentation.
* Every attachment required by the application-provided Qt Quick render target
  is owned and recreated together by `QuickUiLayer`.
* Actual swapchain state controls final output encoding.
* Operating-system display telemetry is advisory input to target selection and
  invalidation.
* Color and luminance meaning must be explicit when a texture crosses a
  subsystem boundary.
* Source SDR/HDR/color-space differences terminate at the video producer; the
  final compositor consumes one display-targeted linear contract.
* Display-dependent video results must be rerenderable after display changes,
  including while playback is paused.
* Surface reuse requires matching device, display-target, content, and
  description state. Swapchain identity is not part of that key.
* Resource mutation occurs at engine-owned render points.
* Page layout crosses into presentation only through root-logical viewport
  geometry and visibility.
* UI-only frames do not require a fabricated rendered-video surface.
* Rendering remains demand-driven when no layer is changing.
* Platform-specific display observation stays behind
  `DisplayStateProvider`.
* Final output transfer follows the selected presentation-surface contract;
  piecewise sRGB, gamma 2.2, and extended linear are not interchangeable labels.
* Qt remains the sole native Wayland toplevel, Vulkan surface, and managed-
  color surface owner.

ADR 0004 adds these now-implemented ownership invariants:

* A factory-selected graphics domain owns the native device, QRhi, generation,
  diagnostics, target selection, and deterministic device teardown.
* The active video producer owns the target instance returned by the domain;
  the target owns its composition-visible resources and submission state.
* Qt Quick, the final compositor, and video rendering share that graphics
  domain when the backend supports direct interop.

## Source layout

The code layout follows current responsibilities without mirroring every class
into its own directory:

```text
src/
    app/            startup, native window, optional window chrome,
                    presentation settings, and QML
    graphics/       graphics factory, device-domain contract, and backends
        backends/
    media/          retained decoded frames and FFmpeg integration
        ffmpeg/
    playback/       media-session lifecycle and active request worker
    platform/       operating-system display observation
        linux/      Wayland capability inventory and window-scoped Vulkan state
    presentation/   output policy, QRhi orchestration, layers, and compositor
        shaders/
    video/          rendered surfaces, producers, and target interop
```

Future audio, subtitle, and diagnostics source directories should be
added when those subsystems have concrete code. Cross-directory includes use
the responsibility-qualified path so dependencies remain visible.

## Verification

The earlier Debug checkpoint built with Qt 6.11.1 and MSVC. Current native
acceptance is tracked in the [December plan](../../plans/cross-cutting/2026-12-18-dependency-upgrades.md).
Pure presentation-target,
viewport, rendered-surface reuse, and target-diagnostic policy have automated
coverage. A headless real D3D11 QRhi test creates the production graphics
domain, drives both diagnostic producers through the shared interface, renders
into RGBA16F, composes with the production final pass, and reads back both
boundaries. The QRhi case checks analytic extended values, orientation,
placement, SDR encoding, non-unity extended-linear scaling, post-submission
surface reuse, accepted submissions with committed and discarded rendered
states, target resize/revision-driven compositor rebinding, hidden-video
fallback, and premultiplied UI blending. The libplacebo case checks sRGB and
BT.2020/PQ input, pattern-layout correspondence, reference-white normalization
for SDR targets at 80, 100, and 203 nits, an exact 203-nit PQ patch at surface
`1.0`, and one fixed 1000-nit PQ signal against a 600-nit display target at
those same reference whites. It verifies unchanged surface-relative values
while the signal fits, highlight compression when available headroom falls
below the source, target minimum luminance, one explicit software input upload,
shared-target synchronization, zero output copies, exactly one final
presentation scale, pixel-validated texture rewrap after resize, and producer
destruction/rebinding. A sustained 60-frame probe
uses a fixed 640×360 input and a 1100×600 target; it reports local throughput
without imposing a machine-independent CI threshold.

A separate headless test opens manifest-hashed PPM and Matroska/FFV1 fixtures
through real FFmpeg demux/decode and retains immutable frames after decoder
teardown. The RGB case captures both video and composition output and verifies
copy diagnostics plus target-only rerender reuse. The compressed YUV case
verifies exact decoded plane samples, BT.709 limited-range conversion, timing,
and non-square-pixel metadata. A third pinned H.264 scenario decodes a real
D3D11VA NV12 frame on the graphics-domain device, copies the retained texture
slice into a cached exact-size texture, asserts zero input CPU transfers, one
input GPU copy, and zero output copies/transfers, and compares the complete
captured border at 2× output size against software decode. The NV12 case also
exercises a nonzero crop; a Main10 HEVC fixture exercises the same P010 path.
CTest
requires D3D11VA for this target rather than treating a missing capability as
green coverage. The FFV1 and H.264 fixtures are also decoded as complete
three-frame streams through the bounded continuous path, including simultaneous
retention of three D3D11VA surfaces. A fixed mastered PQ fixture,
P012/P016 capture,
renderer image corpus, cross-backend capture, and recorded runtime display
matrix do not exist yet.

The built GUI has also completed an automated four-second startup liveness
smoke with the configured Qt runtime. It created the normal application path
and remained alive until the harness terminated it. This is useful crash
coverage, not a visual assertion.

On Ubuntu 26.04 under WSLg, the production Linux path selects native Wayland,
inventories an unmanaged assumed-sRGB surface, creates a Vulkan 1.3 QRhi device
on llvmpipe, imports it into libplacebo, and renders a real software-decoded
video-only fixture into the direct RGBA16F target and visible swapchain. The
fullscreen scenario covers normal/fullscreen and maximized/fullscreen
transitions, frame continuation, and teardown. Vulkan standard and
synchronization validation report no relevant errors. This environment has no
`/dev/dri`, managed-color protocol, HDR display, or audio proof; those claims
remain gated on appropriate native systems.

The project-wide testing approach is defined in
[../../TESTING.md](../../TESTING.md), with active graphics-related bootstrap
work in [../testing/PLAN.md](../testing/PLAN.md).

Before treating the presentation prototype as stable, manually verify:

* SDR display and SDR swapchain fallback.
* HDR enabled and disabled on an HDR-capable Windows display.
* Window movement between displays with different HDR state and scale.
* Device-pixel-ratio and resize behavior.
* Occlusion, minimize/restore, and native surface recreation.
* Static demand-driven rendering with animation disabled.
* Device-loss recovery where a reproducible test mechanism is available.
