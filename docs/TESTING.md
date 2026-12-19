# Testing strategy

## Status and intent

The [AppImage build](../packaging/appimage/README.md) exercises the packaged QML
and application A/V playback boundaries in a separate Ubuntu 26.04 container
without the builder's Qt/QML installation, and checks that the Qt/media
libraries resolve from the bundle rather than system copies. A public Qt
icon probe checks rendering of the four symbolic window icons
with host Adwaita assets and bundled theme/SVG plugins. Portal picker dispatch
requires a native session-bus check; probe exit alone does not prove it.
Weston, lavapipe and a Pulse null sink provide the native Wayland, software
Vulkan and audio edges. This
does not replace native-driver VAAPI/DRM PRIME or compositor/HDR validation;
packaged hardware evidence is tracked in the
[delivery plan](plans/cross-cutting/2026-10-17-docker-appimage.md).

This document defines SunPlayer's testing direction. It is an architectural
guide, not a requirement to build every layer before the corresponding player
feature exists.

The October 22 color-pipeline refactor has current acceptance work tracked in
[its delivery plan](plans/video-rendering/2026-10-21-color-pipeline-simplification.md)
and the [render-output section](#render-output-tests) below. Earlier platform
run counts and captures in this document remain historical checkpoints.
They do not establish execution of this change on Windows/macOS or acceptance
of the new native Wayland SDR/PQ transitions.

SunPlayer integrates timing, concurrency, color metadata, native GPU resources,
operating-system display state, and physical output. A large suite of tests
against mocked collaborators could be fast while proving little about those
boundaries. The default regression test should therefore exercise the highest
practical public boundary with real dependencies and representative data.

The practical boundary changes as the player grows. Today the repository has
Windows, Apple-Silicon macOS, and native-Wayland QRhi presentation paths plus
asynchronous synchronized A/V playback,
so useful tests cover display-target policy, resource-generation contracts,
real QRhi composition, bounded frame-mailbox backpressure, stop-aware packet
channels, timestamp-driven selection, active-source/session lifecycle, and
retained software/D3D11VA `AVFrame`s, single-pass A/V decode and resampling,
callback-safe PCM/metadata buffering, and real cubeb default-route lifecycle
boundaries on Windows, macOS, and Linux. A deterministic production-session scenario
now uses presented audio
as the video scheduler's clock. Embedded-subtitle coverage crosses the same
single FFmpeg operation, real libass and bitmap rendering, the QML track menu,
and final QRhi composition. A registered real-process scenario additionally
crosses the production executable, default audio device, QML viewport,
libplacebo render, and swapchain for an audio-first source. As buffering and
device recovery arrive, deterministic whole-pipeline scenarios should become
the bulk of behavioral coverage.

In `media-session`, check the live muted playback position immediately, but
wait for the monitor's sampled frame count to match all frames presented by
the controlled sink. A reliable earlier snapshot can still be stale. Likewise,
`Ready` can precede selection of the first frame after a seek. The paused
inter-frame seek test services `updateRequested` with `prepareForPresentation`
because there is no renderer or periodic playback tick to select a late frame.
Wait for seek completion, then check the exact position and frame timestamp.

### FFmpeg video groups

Run `ctest --test-dir cmake-build-debug -j 6 -R '^ffmpeg-video-' --output-on-failure`
to run the video groups and the timeline unit test in parallel. The former
`ffmpeg-first-frame` CTest is split into twelve registrations sharing one
executable. Each process owns its graphics state. The four expensive HDR
input rows run separately; each retained-frame sequence stays together.
When adding test slots or HDR input rows, update `tests/CMakeLists.txt`
and compare the selected cases with `sunplayer_ffmpeg_first_frame_tests -datatags`.
Running the executable without selectors still runs the entire suite serially.

The October 2026 VAAPI slice uses real FFmpeg/libplacebo render captures
on native Wayland. Software SDR, PQ, HLG,
HDR10+, Dolby Vision and reference-white cases run on lavapipe. VAAPI rows
compare NV12/P010 output against software, reject stale generations, classify
an unavailable importer, and decode/render 24 inter-frame H.264 frames followed
by a seek with keyframe preroll. The existing MediaSession scenarios protect
the one-shot software restart and captured logical position.

Optional runs skip unavailable VAAPI devices or unsupported codec rows.
`SUNPLAYER_REQUIRE_VAAPI=1` turns those gaps into failures on hardware runners:

```sh
SUNPLAYER_REQUIRE_VAAPI=1 ctest --test-dir build/linux-debug -R '^ffmpeg-video-hardware-import$' --output-on-failure
```

The execution environment must provide native Wayland, Vulkan, the matching
DRM render-node permissions, and a working VAAPI driver. Run hardware tests
outside sandboxes that hide DRM nodes. On the native Intel Arrow Lake host,
installing the missing iHD media driver resolves initialization; the VAAPI
delivery passed all 35 CTests with required VAAPI, with 30 rendering results
passed at that checkpoint. The WCG rendering executable now reports 35 passed,
0 failed, five other-platform skips, and no VAAPI skips. AMD modifier imports,
asynchronous busy-surface retirement stress, and device-loss injection remain
uncovered. This slice does not add a driver simulator.
The October delivery evidence is recorded in the
[Linux GPU decoding plan](plans/cross-cutting/2026-10-17-linux-gpu-decoding.md).

The WCG SDR extension adds independent final-compositor GPU oracles for D65
and D50/CAT16 in FP16 and UNORM8, signed extended-BT.709 P3 red, sRGB UI and
subtitle composition. A synthetic P3 decoded AVFrame exercises retained-input
P3 → sRGB → P3 rerendering with one import. Policy tests cover SDR headroom,
explicit capability requirements and generation-bounded rejection. Native
playback accepts the exact preferred primaries and zero-black `(0,80,80)`
SDR luminance declaration; the observed swapchain is XRGB8888. These establish
pixel/protocol correctness, not measured panel calibration or live physical
multi-monitor movement. See the
[WCG SDR delivery plan](plans/graphics/2026-10-17-wayland-wcg-sdr.md).
The final WCG full serial run passes 34/35 CTests; the untouched MediaSession
inter-frame seek assertion is intermittent (it passed the preceding serial
rerun). The earlier parallel run also hit cancellation/playback-smoke timing
failures that pass serially. See `DEFERRED.md`; this is not an all-green
full-suite claim.

The earlier Ubuntu system build compiles that shared media, subtitle, playback,
and UI graph plus the native-Wayland Vulkan path. It passes 26 Linux CTests and
QML lint, including a device-backed system-cubeb lifecycle, real audio-first
application playback, FFmpeg/subtitle fixtures, system dependencies, exact
unmanaged-sRGB versus managed-gamma-2.2 surface encoding, version-2 managed
HDR10 capability/stable-mode selection and bounded rejection, and
application-chrome layout/state behavior. A WSLg production scenario exercises
the real Qt Wayland window, llvmpipe Vulkan device, libplacebo direct target,
redirected QML, swapchain, fullscreen/restoration, and teardown under Vulkan
validation.
The Linux-only `wayland-window-shadow` scenario runs a real Qt Wayland client
against Qt's compositor, captures SHM pixels and verifies shadow falloff and
corner symmetry, empty input region, below-parent stacking, unchanged xdg body
geometry, maximized/fullscreen suppression, each same-size tiled-edge change,
resize, integer scale, exhausted-buffer recovery and surface recreation/teardown.
Its server withholds both buffers during resize/fullscreen, then releases them
to verify convergence to the latest geometry. This tests native protocol and
buffer ownership, not physical HDR blending or mixed-DPI desktop appearance.
The same scenario temporarily removes the client's runtime storage, then
restores it and revisits the failed size after another successful size to
verify geometry-bounded recovery without terminating the parent window.

The QML shell scenario verifies menu overflow behavior: a long subtitle list
must have a constrained viewport with scrolling enabled and remaining content.
Wheel scrolling is manually verified; offscreen wheel animation was inconsistent.
The same suite covers Basic, Fusion,
and, on Windows, FluentWinUI3. It also protects the outline's
media-independent visibility and DPR-derived thickness, suppression while
maximized/tiled/fullscreen, and restoration when floating. The native shadow
test also verifies forwarding and clearing of all four applied tiled edges.
The original missing-
outline regression is additionally covered by an interactive production WSLg
check because the component test cannot observe the redirected GPU texture.
The shell runs under both Basic and Fusion styles. It checks all four HDR Lab
switch label colors, an idle overflow button with a light background/dark
foreground palette, and visible Tab-reason focus highlights on the custom
transport and window buttons. This verifies focus indication, not complete
Tab traversal or native Windows/macOS rendering; those remain desktop checks.
One bounded run completes; two other attempts timed out on cursor-state
convergence, so this is narrow path evidence rather than complete WSLg
lifecycle acceptance.
WSLg's Pulse-compatible cubeb output and advancing application audio clock are
proven, and a user-confirmed real-file run is audible through WSLg. Native
PulseAudio/PipeWire-Pulse acoustic output and live default-route switching,
broader native GPU behavior, AMD VAAPI import, and HDR display behavior
remain unproven. Native managed display-primary gamma-2.2 presentation now
passes production playback and protocol acceptance. Intel VAAPI import and
offscreen Vulkan captures now pass on the native host as recorded above. The production Linux build compiles the
shared final BT.709-to-BT.2020/PQ shader. Its analytic GPU pixel oracle remains
inside the Windows-only real-compositor test and covers neutral reference white,
signed pre-matrix input/post-matrix clamping, and ordinary color. This is not
Linux HDR10 WSI or native-output evidence.

The Apple M2/macOS 26 lane exercises the real Metal QRhi device, same-device
libplacebo Vulkan/MoltenVK target, direct RGBA16F Metal texture import,
GPU-only handoff plus pre-submission target replacement, VideoToolbox
NV12/P010 plane import, AudioUnit output, subtitle composition, seeking, and
production application playback. Deterministic captures cover SDR
and the shared PQ, HLG, HDR10+, and Dolby Vision Profile 8.1 tone-mapping path.
The connected built-in display reported current EDR headroom `1.0` and
potential headroom `2.0`. A user-confirmed multi-display move and return now
preserve video, UI color, and EDR mapping; physical extended-output
measurement, live HDR/SDR switching, a broader display matrix, and live
default-audio-route movement remain native-hardware checks. Playback is
user-confirmed audible on the current default device. The
post-transition-fix and post-review Debug suite passes all 26 registered tests
in 24.55 seconds; every registered application scenario exits itself. Bundle
closure and macOS 13 dependency
compatibility remain packaging checks.

The central principle is:

> Optimize for meaningful behaviors that can be reproduced, not the number of
> tests or conformance to a fixed test pyramid.

## Coverage shape

SunPlayer aims for complementary layers rather than a prescribed ratio:

```text
          Guided or automated physical display lab
        Real operating-system, GPU, device, and monitor tests
      Actual application scenarios through a private control channel
    Deterministic subsystem and whole-pipeline scenarios with real libraries
  Focused tests for dense, deterministic policy, state, math, and concurrency
```

Higher layers prove more of the deployed system but cost more and can have
noisier failure signals. Lower layers remain valuable where they provide a
stronger oracle, faster exploration, or deterministic coverage of many state
combinations.

### Hosted CI capability boundary

The root CI workflow is configured as two direct platform jobs and can also be
run manually without entering release mode.
Linux uses Ubuntu 26.04 system dependencies plus headless native Wayland,
lavapipe Vulkan, and a PulseAudio null sink, and intends to run all registered
Linux CTests. That lane exercises production interfaces against controlled
software services without claiming native GPU, VAAPI/DRM PRIME import,
color-management-v1, HDR, physical display/audio, default-route migration, or
acoustic A/V synchronization.

Windows builds all production and test targets with exact Qt 6.12.1 and the
root vcpkg manifest, runs QML lint, and runs CTest with `-LE "device|gpu"`.
The exclusion reflects the production hardware-only D3D11 device and live
default-audio-device contracts; no WARP or CI-only product fallback exists.
`ffmpeg-video-decode` runs five software-only cases on hosted Windows.
Linux initializes Wayland and Vulkan in that executable even for decode,
so all twelve groups keep the `gpu` label there.

This workflow is implemented and locally validated configuration. A first
successful GitHub-hosted run remains required before either lane is recorded
as passing hosted evidence.

Use the highest boundary that:

* Exercises the behavior that can realistically fail.
* Produces a deterministic and diagnostically useful result.
* Has acceptable execution cost for its intended cadence.

A real dependency is preferred when testing its integration contract. It is
not automatically useful when unrelated hardware or timing noise obscures the
assertion.

## General rules

* Use real FFmpeg, libplacebo, libass, queues, scheduling, and QRhi composition
  when the scenario is intended to validate their integration.
* Replace only the edge that needs control: for example the monotonic clock,
  physical audio sink, display provider, unreliable byte source, or physical
  monitor.
* Wait for explicit completion or state transitions. Do not make correctness
  depend on a fixed sleep.
* Assert what the player did through public state, structured diagnostics,
  captured output, and externally visible behavior.
* Keep queues, retries, timeouts, and resource pools bounded and observable so
  their invariants can be asserted.
* Record the exact backend, device, dependency versions, fixture identity, and
  relevant capability state for environment-dependent results.
* Treat a missing hardware capability as reported missing coverage, not a
  silent pass.
* Automated tests must not display modal application, loader, crash-reporting,
  or operating-system dialogs. Configure runtime dependencies and platform
  error handling so failures are captured by the runner and terminate with a
  useful nonzero result.
* Add a reproducible regression for a significant bug when practical. When it
  is not practical yet, document the coverage gap and the manual reproduction.

## Framework and tooling direction

### Adopt first

Use CTest as the common test registry and runner. CMake's `include(CTest)`
provides the `BUILD_TESTING` option, and test targets should only add their
dependencies when that option is enabled.

Use Qt Test for the initial C++ tests. It is already aligned with the Qt event
model and provides data-driven tests, signal observation, GUI event simulation,
and benchmarking without another test framework. `QSignalSpy` can wait for
observable Qt completion signals where a direct synchronous assertion is not
appropriate.

Sources:

* [Qt Test overview and CTest integration](https://doc.qt.io/qt-6/qtest-overview.html)
* [QSignalSpy](https://doc.qt.io/qt-6/qsignalspy.html)
* [CMake CTest module](https://cmake.org/cmake/help/latest/module/CTest.html)

### Add when a concrete need appears

Qt Quick Test is suitable for isolated QML models and components. It does not
replace tests of SunPlayer's redirected Quick rendering, custom input forwarding,
or actual presentation path.

A future private application-control channel can use
`QLocalServer`/`QLocalSocket`, which map to named pipes on Windows and local
domain sockets on Unix. That is a plausible implementation, not yet an
interface decision. Build it when several whole-application scenarios need the
same orchestration rather than designing a protocol ahead of the player.

OpenEXR is a strong candidate for floating-point reference images because it
stores half- or full-float HDR channels and colorimetric metadata.
OpenImageIO's comparison tools are a candidate for standard error statistics,
thresholds, and difference images. Adopt them only when a real renderer corpus
justifies the dependency; an initial analytic QRhi smoke test may compare raw
readback values directly.

Sources:

* [Qt Quick Test](https://doc.qt.io/qt-6/qtquicktest-index.html)
* [QLocalServer](https://doc.qt.io/qt-6/qlocalserver.html) and
  [QLocalSocket](https://doc.qt.io/qt-6/qlocalsocket.html)
* [OpenEXR technical introduction](https://openexr.com/en/latest/TechnicalIntroduction.html)
* [OpenImageIO image comparison](https://openimageio.readthedocs.io/en/stable/imagebufalgo.html#image-comparison-and-statistics)

Do not select a scenario syntax, YAML library, property-testing framework,
native UI automation tool, or image-corpus dependency until a concrete scenario
shows that it improves clarity or coverage.

## Design for controllability and observation

Testability should be designed into subsystem boundaries without turning the
application into a test harness.

### Completion and state events

Long-running operations should have observable state transitions or completion
events. Likely examples include:

```text
source-opened
tracks-discovered
decoder-selected
frame-decoded
frame-rendered
frame-presented
seek-completed
buffering-started
buffering-ended
display-state-changed
device-recovered
error
```

Names and payloads should be defined with the owning subsystem. The important
contract is that tests can wait for the real operation rather than infer
completion from elapsed wall time.

Events that can be invalidated by seek, reopen, or device recreation should
include the relevant session, seek, device, frame, or audio-output epoch.
Display capability events normally converge by comparing the latest semantic
target; protocol-supplied asynchronous identities remain local to that
protocol.

### Structured diagnostics

User-facing diagnostics and test observation should come from the same
structured source where practical. As subsystems arrive, a snapshot should be
able to describe:

* Source, container, selected streams, and normalized timestamps.
* Effective color metadata and which source supplied each override.
* Decoder, hardware device, and decoded-frame storage.
* Graphics adapter, QRhi backend, libplacebo backend, and render-target
  description.
* Semantic display target supplied to libplacebo and its update reason.
* Known CPU and GPU copies and explicit fallback reasons.
* Queue depths, buffering state, clock position, and active generations.
* Presented, repeated, stale, and dropped frames.
* Audio underruns, device changes, and recovery state.

Fields should be added with the implementation that can report them accurately.
Unknown must be distinct from zero or none.

### Controlled edges

Narrow replaceable interfaces are appropriate for:

* Monotonic time and timer advancement.
* The audio device callback and presentation estimate.
* Platform display-state observation.
* Source reads, stalls, disconnections, and cancellation.
* Fault injection for allocation, decoder initialization, and device recovery.

These seams control nondeterminism. They should not replace FFmpeg,
libplacebo, libass, the real queue implementation, or the real compositor in a
test whose purpose is to validate those components.

### Future application-control channel

Once actual-application scenarios need interactive coordination, the test
runner should be able to launch the real binary with an isolated profile and
opt-in local control endpoint, conceptually:

```text
sunplayer --isolated-profile=<temporary-directory>
        --test-control=<unique-local-name>
```

The channel should:

* Exist only when explicitly enabled.
* Be local to the machine and restricted to the current user where supported.
* Use framed, versioned, machine-readable messages.
* Drive user-level commands rather than private implementation calls.
* Stream structured events and diagnostics.
* Support clean termination and bounded timeouts.
* Avoid becoming a supported public remote-control API accidentally.

Early tests can call public subsystem APIs in-process. The out-of-process
channel is justified when it removes duplicated orchestration and proves
startup, shutdown, and application wiring that in-process tests cannot.

The current `--verify-initial-background`, `--playback-smoke`,
`--fullscreen-smoke`, and Windows-only `--file-drop-smoke` modes are
deliberately narrower than that future channel.
The Windows-only initial-window probe sends native erase to the real unshown
presentation window with a contrasting memory DC and requires black output. It
also requires that HWND to be unowned, neither child nor popup, and retain its
native resize and maximize capabilities. On that same window, setting and
clearing `cursorHidden` must apply and remove `Qt::BlankCursor`. QML shell
tests separately exercise the idle timer and pointer movement. Inspect
physical cursor visibility across real fullscreen transitions manually.
The media scenarios each open one positional file and observe production
application state directly. File-drop smoke injects one native copy drop;
playback smoke waits for distinct video
revisions plus live Cubeb-derived audio-master clock progress; fullscreen smoke
drives native F11, Escape, Space, and a redirected double-click at client center
while checking normal/maximized restoration, the framed native-window contract
after each restoration, and continued video and audio-clock presentation
through both fullscreen transitions. Entry does not require cursor inactivity.
All four report a process result and exit. Keep these modes small until
scenarios need shared interactive command/event orchestration.

All four real-window verification modes select an explicit INI settings file
inside a retained `QTemporaryDir`. The directory outlives final settings
synchronization, and the scenarios neither inherit nor modify the user's
native registry, macOS preferences, or XDG configuration.

The focused `application-settings` Qt Test also uses only temporary explicit
INI files. It covers missing defaults, valid round trips after recreation,
portable boolean representations, malformed/non-finite/out-of-range values,
corrupt input, deterministic access failure, warning deduplication, unknown-key
preservation, and independent per-key writes. It deliberately does not assert
Qt-owned registry, preferences, or XDG paths. It also verifies explicit-path
stores are temporary independently of backend. The public SettingsStore contract
regression verifies shared metadata/preference writes, missing/default behavior,
scalar persistence and exact/group removal preserving prefix siblings. Jellyfin
metadata is restored through a recreated real store without touching credentials.
AppImage consent uses the same injected store and retains its existing integration
coverage. Packaged Windows uses SDK LocalSettings, which hosted unpackaged tests
cannot exercise. The user reports that the installed LocalSettings build works.
The detailed manual regression checklist remains: change a preference and restart,
sign in with Remember me and restart twice, then sign out and restart to verify
restoration stays disabled. Those steps were not individually reported.
Tokens must remain in PasswordVault, with only metadata in LocalSettings.

Fullscreen smoke pre-seeds that isolated store before constructing the real
window. It verifies restored volume and capability-gated blanking, changes the
same writable volume property used by QML, exercises blanking changes, and
re-reads the store to prove per-key write-through. Where blanking is
unavailable, the enabled stored value must remain unapplied and unmodified.

The Player component scenario also checks the persisted other-display
blanking menu command through a supported-capability window fake. It proves
visibility and checked-state/property wiring, not native multi-monitor
placement. The registered Windows fullscreen smoke enables the option and
checks the real companion count, target screens, fullscreen/non-focusable
flags, and destruction on exit. Acceptance still requires two physical Windows
displays to confirm black pixel coverage, move the presentation window between
displays, verify keyboard focus remains on Player, and disconnect/reconnect a
secondary display. Do not substitute the QML fake or window-topology checks for
that native evidence.

## Focused deterministic tests

Use focused tests where the oracle is stronger than an end-to-end result:

* Timestamp and time-base arithmetic.
* Clock anchoring and drift policy.
* Seek-generation invalidation.
* Bounded-queue cancellation and backpressure.
* Color-metadata precedence.
* Display-target and SDR-white calculations.
* Render-surface device/display-generation validity.
* Subtitle coordinate and avoidance geometry.
* Track-selection policy.
* Error and recovery state transitions.
* Cache interval merging and invalidation.

Avoid tests that merely assert one implementation object called another
implementation object's method.

## Deterministic pipeline scenarios

As features become available, these should exercise the real implementation
through a controlled outer boundary:

```text
pinned media fixture
→ actual source and FFmpeg demux/decode
→ actual queues and scheduler
→ actual libplacebo and libass
→ actual QRhi compositor
→ offscreen or controlled presentation target
```

Use a controlled clock or audio sink only when the scenario needs deterministic
advancement. A scenario should describe behavior such as opening, selecting,
playing, seeking, changing display state, capturing output, and checking
diagnostics rather than internal method sequences.

The first pipeline scenarios should grow with implementation milestones:

1. Procedural producer to explicit video surface to final QRhi compositor.
2. libplacebo-rendered known software frame to final composition.
3. First FFmpeg-decoded frame from a pinned lossless local image.
4. Complete three-frame compressed BT.709 YUV software/hardware drain.
5. Twelve-frame bounded queue, play/pause/replay, timestamp selection, due
   dropping, and end of stream through the real session.
6. Sparse-GOP/B-frame seek with decoded preroll and generation invalidation.
7. Display-target change with rerender.
8. Audio-backed playback and A/V synchronization, including seek, unequal
   stream duration, drain, and terminal output failure.
9. Audio-first actual-application playback through production FFmpeg, Cubeb,
   QML, QRhi, libplacebo, compositor, and swapchain boundaries.

## Test output and CI reliability

All registered tests set `QT_FORCE_STDERR_LOGGING=1` so Qt Test output is captured
by CTest even without a Windows console. Linux and Windows CI use CTest's single
JUnit report for the complete executed suite and upload it with `Testing/Temporary`
logs on success or failure. `--output-on-failure` prints failed test diagnostics;
there is no test-name-specific report collection. The three shell styles have a
60-second suite budget; individual observable-state waits remain unchanged.

The decoder cancellation regression includes an already-completed video stream.
The original backpressure scenario is also stress-tested under constrained CPU
scheduling; aggregate cancellation must not depend on video/audio completion order.

## Media fixture corpus

The corpus should be small, purpose-built, pinned, and expanded alongside
features rather than assembled speculatively.

Each fixture should include:

* A stable filename and cryptographic hash.
* License and provenance.
* The generating script and pinned tool versions when generated.
* Expected stream, timing, color, audio, and subtitle properties.
* The behaviors and coverage tags it exists to exercise.

Tests should consume pinned fixtures. Binary video/audio inputs should not be
regenerated implicitly during tests. Regeneration should be an explicit
maintenance operation so upgrading the local FFmpeg executable cannot silently
change test inputs.

Initial additions should be narrowly tied to milestones:

* An analytically known linear color pattern for the video-surface boundary.
* A tiny lossless RGB image for the first real demux/decode/import boundary.
* One small SDR container for continuous integration. The current
  Matroska/FFV1 fixture covers deterministic compressed software YUV, limited
  range, BT.709 metadata, timestamps, and non-square pixels. Its twelve-frame
  playback variant crosses the three-frame mailbox capacity. A pinned
  Matroska/H.264 fixture covers three-frame D3D11VA decode and retention,
  retained NV12 import, complete
  BT.709 signal metadata plus PTS, duration, time-base, derived frame-rate, and
  SAR assertions, crop-relative and complete-border hardware/software output
  comparison, one input GPU copy, zero input CPU transfers, and zero-copy output
  diagnostics. A second pinned Matroska/H.264 fixture contains
  closed sparse GOPs and B-frames for dependency-safe keyframe seek,
  presentation-order preroll, and exact requested-frame publication.
  A two-frame Matroska/FFV1 fixture places its second intra frame at 3000
  seconds and catches narrowing of long absolute seek positions through the
  real demux/decode boundary without requiring a large media file.
* Six lossless Matroska/FFV1+FLAC fixtures cover the shared A/V operation,
  resampling, shared nonzero timing, flash/impulse markers, and production
  audio-master scheduling. They include equal three-second streams; short and
  high-frame-rate video tails after one second of audio; opposite audio/video
  start offsets including a packet-budget-exceeding late-audio case; and a
  midstream audio gap. Together they exercise terminal audio position, clean
  zero-output audio after a seek, clock handoff after drain, complete leading
  source silence, due-first-video scheduling, startup liveness, and midstream
  discontinuity handling.
* A deterministic DTS/Matroska fixture exercises 512-sample audio frames in a
  millisecond stream time base. Two independent full decodes must preserve
  exactly 144,384 contiguous PCM frames without inventing silence.
* A deterministic four-stream Matroska fixture interleaves two constant-luma
  FFV1 streams, including a shorter alternate, and two opposite-polarity FLAC
  streams. Decoder coverage proves initial and explicit stream selection from
  actual pixels and PCM; session coverage proves same-position generation
  replacement, endpoint clamping, play-intent preservation, and selection
  retention through seek; QML coverage proves the checked menu wiring. A tiny
  two-program MPEG-TS fixture proves that selection does not mix streams from
  unrelated programs.
* Four deterministic, four-frame Main10 HEVC elementary streams cover
  BT.2020 limited-range static HDR10/PQ with explicit mastering and content-
  light metadata, HLG, a two-scene HDR10+ sequence, and Dolby Vision Profile
  8.1 over an HDR10 base layer. Their manifests record exact hashes, pinned
  generator versions, source JSON, and analytical patch values. Raw HEVC is
  intentional: repeated generation is byte-stable, while existing Matroska
  fixtures already cover container routing and seek. Each HDR acceptance row
  performs one production FFmpeg demux/decode operation and renders the
  retained frames rather than probing or parsing the file a second time.
* Three subtitle Matroska fixtures cover native ASS and FFmpeg-converted
  SubRip, an embedded purpose-built test font, and byte-generated PGS
  compositions with multiple regions, authored colors and positions,
  replacement, open-ended display, and explicit clear. The same PGS stream is
  also muxed with Matroska zlib `ContentCompression`; decoding that checked-in
  container through the production operation guards the required
  `ffmpeg[zlib]` feature. The fixtures cross production demux/decode rather than
  a private subtitle parser.
* Subtitle failure coverage rejects a decoded PGS event at the production sink
  and proves that the subtitle worker drains while real audio and video still
  reach EOS. Renderer coverage separately proves generation-latched failure,
  next-generation recovery, and bitmap placement into a scaled, offset video
  viewport.
* Further external-subtitle, audio, corruption, range/bit-depth, dynamic-HDR
  profile, and unusual-format fixtures only as those features arrive.

FFmpeg FATE is valuable validation for the exact FFmpeg dependency build, but
it tests FFmpeg rather than SunPlayer's integration. The same distinction applies
to libplacebo's upstream suite.

Sources:

* [FFmpeg Automated Testing Environment](https://ffmpeg.org/fate.html)
* [libplacebo upstream testing](https://github.com/haasn/libplacebo#testing)

## Render-output tests

The renderer provides two useful capture boundaries:

```text
FFmpeg → libplacebo → [display-targeted video capture]
                              ↓
                    QRhi final compositor
                              ↓
                       [composition capture]
                              ↓
                          swapchain
```

Video capture tests source metadata mapping, target description, tone mapping,
gamut mapping, scaling, native-frame import, and lifetime. Composition capture
adds geometry, letterboxing, subtitle/UI placement and luminance, alpha
composition, and application-owned output conversion.

Reference-white regressions must hold target headroom, primaries, source frame,
and normalized target black fixed while varying only reference white. The same decoded
production surfaces must cross the final compositor: Windows expects the
`W / 80` ratio, while macOS and managed Wayland use final scale one. Changing
headroom at the same time is a compression test, not a valid white-scaling
oracle.

Source HDR reference white is a separate preference from platform white.
Retained-frame GPU tests vary 203/150/100 nits with fixed platform white and
headroom, check a round trip to 203, preserved import count, bounded highlights,
and the uncompressed PQ ratio. SDR and HLG captures remain byte-identical.
Headroom-one sweeps and final composition exercise both 100 and 203.
Persistence and Settings tests cover bounds, invalid values, presets, and
slider/numeric-field synchronization without refresh-triggered edits.

Absolute PQ GPU coverage keeps physical peak fixed while changing platform
white and compares the real final compositor output for PQ, HDR10+, and Dolby
Vision. An uncompressed 50-nit PQ patch checks the scRGB value near 50/80 with
an explicit minimum and tolerance; positive black must use the affine
`(L-B)/(W-B) * W/80` oracle rather than exact scale-only equality.
Source-reference changes are ignored only in effective Absolute mode;
unavailable output returns to adaptive pixels. Retained-frame tests toggle
preference and capability without reimporting the frame. HLG and SDR input
remain unchanged. Unit tests cover known SDR overriding a stale HDR backend,
unknown physical data, saved preference, greyed-out Absolute controls, and
reference-white controls following the effective mode. Native monitor movement
and emitted luminance are still manual checks.

Target-black regressions must distinguish unknown minimum from known physical
zero. Coverage includes pinned libplacebo nominal-luminance inference, numeric
BT.2446A samples below 1 nit, and an in-memory high-bit-depth PQ ramp through
the production decoded producer with diagnostics asserting the selected
mapper. Bright-patch monotonicity alone is not a near-black oracle.

The shared-color refactor reuses these producer and final-compositor boundaries.
Its acceptance matrix includes H=1, the next representable H>1 and meaningful
HDR headroom such as H=4; SDR, PQ/Dolby, HLG, HDR10+ and libplacebo HDR Lab;
known-zero, positive and unknown minimum; R=100/203 and supported Absolute PQ;
signed WCG; and UI/subtitle blending. At H=1 compare nonnegative in-gamut SDR
against libplacebo's complete gamma/sRGB output. Above one, use
`(L-B)/(C-B)` and peak `(C*H-B)/(C-B)`; do not assert that affine-normalized peak
is exactly H. The target's unknown-black inference is consistent across source,
operator and transport. Authored ST 2094-40 and explicit Lab Clip remain separate
policy cases. Check all generated final transfers and native white scaling
without repeating physical-black normalization after blending.

The rebuilt Linux Debug suite passes 41/41 CTests using real Intel
`/dev/dri/renderD128` in private Weston GL, isolated XDG directories under `/tmp`
and the host Pulse socket. The Release player build and QML lint pass. Nine
`finalColorEncoding` rows cover every implemented encoding, signed/bright wide
colors, native white scaling and mixed layers.
`unknownSdrBlackPreservesPqNearBlack` separately compares near-black samples
against the complete libplacebo SDR output and a positive-minimum Absolute PQ
library oracle.

The private Weston lacks managed color, so its native-controller case skips
there. A separate required host run of `nativeColorDeclarationTransitions` with
`SUNPLAYER_REQUIRE_MANAGED_WAYLAND=1 WAYLAND_DEBUG=client` passes 3/3 results
(one scenario plus initialization/cleanup) against color-management-v1 v2.
Its hidden `QWindow` is never shown; display states, rejection requests and
generation numbers are supplied by the test. It covers pending PQ superseded
by WCG then PQ, primary changes, same-contract explicit-SDR rejection fallback,
independent PQ/WCG rejection and retry after changing the generation input. The protocol
trace confirms readiness before `set_image_description`.

That scenario submits no swapchain buffers and does not exercise the engine's
format recreation, actual device recreation or physical display movement.
Those acceptance checks remain:
paused SDR→PQ→SDR presentation, primary-only changes without swapchain recreation,
surface recreation, and matching declaration/buffer commits with retained
window/device/media lifetime. Execution of this change on Windows/macOS and
physical-output verification also remain pending. Detailed evidence is in the
[delivery plan](plans/video-rendering/2026-10-21-color-pipeline-simplification.md).

### Wayland color manager negotiation (2026-12-19)

`wayland-color-management` checks both interface versions with and without
mastering metadata. `ffmpeg-video-color-encoding` includes a hidden-window
test that recreates the native surface with feedback pending or absent. On
unmanaged WSLg this reproduced a null-manager crash before the fix. To require
managed coverage, run on each capable host from the Linux build directory:

```sh
SUNPLAYER_REQUIRE_MANAGED_WAYLAND=1 WAYLAND_DEBUG=client \
  timeout 30s tests/sunplayer_ffmpeg_first_frame_tests nativeColorDeclarationTransitions
```

Check `wayland.surface_contract` for the bound version and
`wayland.preferred_description` for the display state. In the protocol trace,
each assignment must follow `ready` (v1) or `ready2` (v2) on that description.

A one-off Qt Wayland compositor experiment with generated server bindings
passed for v1 and v2 (Qt 6.10.2, wayland-protocols 1.47). All 12 assignments
per version followed readiness. With reference white at 200 nits, simulated
peaks of 1000 → 600 → 600 → 800 nits
published headroom 5 → 3 → 4, including reuse of a released v1 ID. The
controlled server is not part of CI. These checks do not prove swapchain
presentation, actual compositor mapping or physical HDR.

### QRhi readback

QRhi supports asynchronous raw texture readback through
`QRhiResourceUpdateBatch::readBackTexture()`. Capture textures must be created
with `UsedAsTransferSource`; multisample targets cannot be read back directly.
Floating-point readback support must be capability-checked, especially on
OpenGL-class backends.

Sources:

* [QRhi texture readback](https://doc.qt.io/qt-6/qrhiresourceupdatebatch.html)
* [Qt's redirected QRhi example](https://doc.qt.io/qt-6/qtquick-rendercontrol-rendercontrol-rhi-example.html)

Every captured image needs an explicit contract:

* Pixel/channel format and byte layout.
* Primaries and white point.
* Transfer function.
* Reference-white and luminance scale.
* Scene- versus display-referred meaning.
* Alpha convention.
* Orientation and valid image region.
* Backend and render parameters.
* NaN and infinity policy.

Prefer independent analytic expectations for constructed patterns. For
goldens, compare with declared absolute and relative tolerances, mean and
maximum error, and the number of pixels exceeding meaningful limits. Add
percentile or perceptual metrics only when their color-space assumptions match
the capture contract.

Do not reduce HDR output to an 8-bit screenshot as the correctness oracle.
Exact equality is appropriate only when the producer and format make it a
stable promise.

## Real GPU and operating-system tests

Run representative pipeline scenarios on actual supported graphics
configurations. A redirected offscreen target proves real QRhi, shader, and
resource behavior, but it cannot prove swapchain creation, the desktop
compositor, native display events, or physical output.

Dedicated runs should enable the available graphics diagnostics:

* D3D11 debug layer and information queue.
* Vulkan standard validation.
* Vulkan synchronization validation.
* Vulkan GPU-assisted validation.
* Metal API and shader validation.
* AddressSanitizer and UndefinedBehaviorSanitizer where supported.
* ThreadSanitizer where it produces useful results with the dependency stack.

Standard, synchronization, and GPU-assisted Vulkan validation are distinct
capabilities and should be reported separately.

Sources:

* [Qt graphics debug-layer configuration](https://doc.qt.io/qt-6/qquickgraphicsconfiguration.html)
* [Khronos validation tooling](https://docs.vulkan.org/guide/latest/development_tools.html)

Native display tests eventually include moving a real window between unlike
displays, HDR toggles, SDR-white changes, brightness and profile changes,
hotplug, sleep/wake, mode changes, fullscreen transitions, and paused-frame
rerendering.

Simulation proves shared policy. It does not prove that a platform adapter
observes the real operating-system event or that the monitor emits the expected
light.

On the current macOS host, AppKit observation and the EDR-capable swapchain
selection path run against a real `NSScreen`, while pure tests cover relative
headroom mapping and equal-state reconciliation. The macOS-only
`mac-display-gamut` CTest covers native sRGB/P3 profiles, serialized v2/v4 custom
RGB profiles with D60 white, shared-target propagation, and rejected empty,
truncated, malformed and grayscale profiles. It uses real LittleCMS and no
physical display. Active-display profile querying is a separate native probe;
live profile changes and external displays remain manual checks. See the
[delivery evidence](plans/video-rendering/2026-10-25-macos-profile-gamut.md).

`mac-metal-layer` requires a Cocoa GUI session and Metal. It checks sRGB
tagging on a real QRhi swapchain after substituting a P3 layer declaration.
Its EDR-capable row checks extended linear sRGB and then SDR with EDR
disabled on the same window, skipping that row on SDR-only screens.
This tests the repair, not physical color accuracy or delivery of AppKit
events. Native execution for Qt 6.12.1 is pending.

A user-confirmed
multi-display move and return preserve video, UI color, and EDR mapping after
the Metal surface refresh. This physical event is not synthesized in CTest:
the current public boundary cannot select a second physical `NSScreen` or make
AppKit deliver its backing-property change, and a test-only signal or helper
would not prove that boundary. One clean direct fullscreen smoke passed, and
interactive fullscreen is user-confirmed working. Repeated fullscreen CTest
automation was sensitive to live desktop input and was not registered as a
deterministic test; broader display-transition evidence requires a controlled
or manually recorded run. Cross-platform source/router
coverage verifies that HDR Lab publishes its fixed input geometry so the
shared presentation engine can provision a surface, while component coverage
verifies its active viewport and opaque black diagnostic panels. These tests
do not replace physical-output validation.

The current WSLg lane is intentionally narrower. Its unmanaged assumed-sRGB
surface and software Vulkan device exercise production ownership, rendering,
synchronization, and teardown. A prior video-only fullscreen run returned
status zero, while two attempts timed out waiting for cursor-state convergence.
The current audio-bearing explicit run ended in an unresolved buffer/configure
protocol failure before its final assertion; broader transition acceptance
therefore remains open. These results do not satisfy a
real-GPU, color-management-v1, HDR, VAAPI, compositor-decoration, or physical-
output gate. WSLg's zero-size fullscreen configure warnings, xdg-surface
buffer/configure diagnostics, and broken-pipe messages are recorded as
environment output. SunPlayer does not add a compositor-specific state machine to
suppress them; native compositor transition coverage remains open.

## Physical-output verification

Software capture cannot prove the final operating-system compositor, cable,
display, or acoustic output.

Begin with a guided, recorded manual matrix on available SDR and HDR displays.
Record operating system, GPU, driver, monitor, connection, display mode,
application diagnostics, test pattern, and result.

A later physical lab may add:

* At least one SDR and one HDR-capable display.
* Displays with materially different HDR behavior.
* Supported Windows, macOS, and native Wayland Linux hosts. Linux unmanaged
  assumed-sRGB SDR does not require color-management-v1; managed gamma-2.2 SDR
  and HDR measurement require their respective capability sets from ADR 0018.
  X11 and XWayland remain outside the support and test matrix.
* A colorimeter or spectroradiometer.
* Photodiode and audio-loopback equipment for end-to-end A/V sync.
* Repeatable ambient conditions.

Automate instruments only after the software capture contract and platform
pipelines are stable enough to make measurements actionable.

## Reliability and fault scenarios

Fault injection should exercise the real application and real cancellation,
queue, and recovery code. Controlled source edges may delay, short-read, stall,
disconnect, reject seeks, corrupt selected ranges, or resume.

Assertions should cover:

* UI responsiveness.
* Bounded cancellation and shutdown.
* Correct buffering transitions.
* Abandonment of old generations.
* Bounded queues and resource pools.
* No stale presentation after seek or reconnect.
* Explicit fallback and recovery reasons.

HTTP or in-memory byte-source faults do not prove behavior when a mounted SMB
or NFS filesystem blocks in the kernel. Real mounted-storage failure tests
belong on dedicated hosts when that source model is implemented.

Other later scenarios include audio removal, decoder rejection, surface-pool
exhaustion, allocation failure, graphics-device recreation, malformed
metadata, and close during open or seek.

## Performance and power

Record behavior, not only frames per second:

* Decoder and GPU backend.
* Known CPU/GPU copies.
* Decode, render, and presentation time.
* Frame-present jitter and drops.
* Audio underruns.
* CPU time and wakeups.
* Memory and texture-pool size.
* Renders per decoded or presented frame.
* Activity while paused, hidden, or minimized.
* Adapter selection and available platform energy metrics.

Shared CI should enforce only robust invariants such as bounded memory, no
unchanged paused rendering, no unexpected CPU frame transfer, and absence of
catastrophic timing regressions. Fine performance and power comparisons belong
on stable dedicated machines and should use that machine's historical
distribution.

## Default cadence

Cadence is based on cost and signal quality and may change as infrastructure
matures.

| Cadence | Default coverage |
| --- | --- |
| Every change | Supported builds; focused deterministic tests; available deterministic pipeline scenarios; software fallbacks; documentation/status checks |
| Scheduled or dedicated GPU hosts | Real GPU backends; hardware decode/import; graphics validation; larger corpus; seek/playback stress; source failures; packaged smoke tests |
| Physical lab | Actual HDR/EDR presentation; monitor changes; measurement; A/V output sync; power; driver/GPU matrix |
| Before release | Supported-platform matrix; long playback; suspend/resume; device and display changes; clean package install; configuration migration; exploratory real-media viewing |

A hardware test skipped because a runner lacks the capability must publish that
gap. It must not silently appear green.

## Tests to reject or redesign

Be suspicious of tests that:

* Mock FFmpeg to claim FFmpeg integration coverage.
* Mock libplacebo to claim video-rendering coverage.
* Sleep for a fixed duration and hope an operation completed.
* Assert private method-call sequences.
* Prove only that the application did not crash.
* Compare HDR correctness through an 8-bit screenshot.
* Require exact decoded pixels across unrelated hardware paths without a
  contract that promises them.
* Use a simulated display and claim native multi-monitor HDR support.
* Use an in-memory byte source and claim mounted-filesystem hangs are contained.
* Enforce fine performance thresholds on a noisy shared runner.
* Silently skip missing hardware, validation, or fixture coverage.

These are review heuristics, not automatic rejection rules. A narrow fake or
smoke assertion can still be useful when its claim and limitations are stated
accurately.

## Headroom-selected mapping and retained-frame adaptation

ADR 0040 adds output-specific decoded-HDR choices. Settings tests cover every
valid algorithm/detector combination and invalid entries with valid neighbors;
UI tests switch actual output at fixed state, preserve inactive preferences and
the model during same-output refreshes, and suppress edit signals on refresh.
They also exercise the Advanced disclosure without changing preferences and
check default-enabled HDR10+ with explicit saved-state overrides. The decoded
dual-format regression starts from that default and toggles back to Dolby.
Policy tests cover HDR at H=1 and unchanged authored/scene-only dynamic priority.
Surface tests require output intent to invalidate reuse at equal headroom.
The decoded GPU regression changes algorithms/detection on one retained frame,
checks import reuse and real measured-peak diagnostics, and compares retained
decoder/media-discontinuity output with fresh rendering. The real renderer test
queries measured metadata for known 100-nit PQ against static 1000-nit metadata,
checks the visible effect, toggling off, and fresh-state equivalence after reset.
Older fixed-response fixtures explicitly disable detection and declare output
intent so their existing mapping oracles remain meaningful.

On 2026-10-24, all targets and QML lint built with Windows Qt6.12.0. The full
suite passed 41/42; application-fullscreen also failed in isolation at stage6.
Manual fullscreen/cursor hiding is user-confirmed. Settings UI, compositor and
the extended retained-frame/discontinuity case pass after review fixes. See
[delivery evidence](plans/video-rendering/2026-10-24-tone-mapping-controls.md)
for the explicit native/automation limits.

The decoded HDR fixtures exercise headroom changes through the real producer
and final compositor with known-zero/unknown black. H=1 selects BT.2446A and
H>1 selects spline regardless of surface encoding; pixel continuity across
that intentional operator change is not required. Compare curves with matched
metadata and target inputs, and include meaningful HDR headroom alongside
near-one cases. Wayland tests cover capability gating and the rounded
whole-composition peak independent of gamut and white-point quantization.
These checks do not measure native display luminance or prove compositor
pass-through; managed compositor transitions remain native acceptance work.

The HDR10+ preference regressions cover settings persistence and UI editing,
compatible dual-format selection (including scene-only and late metadata),
paused preference remapping, and authored curves on both SDR and adaptive HDR.
The existing decoded HDR headroom-one sweep now exercises ST2094-40 on HDR10+.

The real-producer tests also retain authored HDR10+ curves when scene average
is zero, checking finite/bounded captured pixels on SDR and HDR. Policy tests
accept version-0 fifteen anchors, version-1 nine anchors, and nonascending
control values while rejecting nonfinite values and unsupported window layouts. A session regression verifies dual-format
label notifications when only HDR10+ presence changes. Output diagnostics now
publish after successful presentation; the Settings-open visual refresh remains
a native manual check rather than a claim of automated UI coverage.

The preference defaults to disabled. Dual-format tests explicitly opt into
HDR10+ and verify paused remapping in both directions. Authored-curve tests
retain ST2094-40 when average metadata is zero, with library-owned luminance
inference and finite output. They do not assert equal brightness across changing
metadata. Native appearance and physical display output remain manual checks.

Subtitle brightness regressions cover saved values, live slider/spin editing,
preset preservation, default reset, and unchanged raster revision. GPU readback
covers 0%, 25%, 80%, and 100% through sRGB, gamma-2.2, extended-linear, and PQ
output. Opaque subtitles remain opaque even at zero brightness; translucent
colored subtitles retain independent opacity and layer ordering.

### Optional Wayland HDR mastering regression

The [December changes](plans/cross-cutting/2026-12-18-dependency-upgrades.md)
add ordered Vulkan format cases to the Linux platform dependency test:
including the reversed channel layout on older Qt, its removal in 6.11.1,
and mismatched pass-through pairs. Verify on system Qt 6.10.2 and 6.12.
`wayland-color-management` checks 600/150 → 812 encoded nits and the PQ cap.
`nativeColorDeclarationTransitions` checks immediate reuse for sub-nit drift
and readiness after a peak change. Verify with a native protocol trace that
only mastering-capable systems replace the description on a peak change,
sending `(0, peak)` without mastering primaries or source light levels.
The D3D11 test checks clipping after conversion; `finalColorEncoding`
checks 8× neutral against a 4× PQ limit and preserves it in linear output.

Both mastering-present and mastering-absent capabilities select HDR on a current
HDR display with PQ, BT.2020 and explicit luminances; SDR display state or missing
required encoding capabilities selects SDR. Independent PQ/display-primary
rejection is bounded to the graphics-device generation.
The prior optional-mastering native regression run passed `presentation-target`,
`wayland-color-management` and `ffmpeg-first-frame` with VAAPI required.
The accepted native PQ description uses `(0,10000,203)`, omits unsupported
mastering requests and precedes XR30 buffer commits. The user confirms HDR
appearance at that checkpoint. The run has no automated playback-smoke completion marker; this
is transport/decode acceptance, not complete smoke, physical calibration or
validation of the later SDR/PQ display transitions.
See [the delivery plan](plans/graphics/2026-10-17-wayland-hdr-optional-mastering.md).

### December dependency regression checks

Require FFmpeg avformat/avcodec/avutil/swresample majors 63/63/61/7 on
Windows and macOS, 62/62/60/6 on Linux. Check header/runtime parity, native
TLS configuration, input protocols, and the splitter on pinned hosts.
Follow protocol checks with actual HTTPS reads, rejection of untrusted peers
and seeking. The video groups compare MaxCLL-only PQ with untagged
fallback at equal black, uses the same control for 50/80 scRGB scaling and
checks the original 0.005-nit mastering black separately. The HDR10+ to SDR
test compares all four patches with [independent predictions](research/2026-12-18-dependency-upgrades.md#windows-debug-captures)
for the linked libplacebo API. With Dolby selected and peak detection off,
the dual-format fixture must render identically to the original Dolby-only
frame, including when the added HDR10+ scene average is zero.
Check Profile 7 without an enhancement layer
separately from the verified 8.1 fixture.
No FEL or device-switching claim follows from a successful link.


## Native desktop media controls

The media-session target covers retained-frame Stop/replay, Stop before initial
open completion, EOF and graphics recovery, replay superseding a saved recovery
position, and stable item identity through decoder restarts. Controlled A/V rows
exercise actual sink pause and Stop before audio creation, then replay from zero.
Basic/Fusion shell coverage checks native jumps/Stop superseding pending UI seeks.

Linux's `linux-native-media-controls` target uses dbus-run-session, real QtDBus
calls, production MediaSession/FFmpeg and ControlledAudioSink. It verifies wire
signatures/types, introspection, raw signed seek bounds, stale/cross-item IDs,
Seeked, volume/rate, fixed capabilities, buffering toggle behavior, clearing and
unregistration. D-Bus is isolated from the developer's desktop bus. Its Qt test
uses offscreen solely for the non-presenting QWindow; it is not X11 support.

Windows/macOS source and callback lifetimes receive independent review, but
native builds, SMTC/Control Center/media-key interaction, competing-player
arbitration, app attribution and live teardown require those platform hosts.
Linux GNOME/KDE shell behavior, long-hold slider extrapolation and daemon-loss
reconnection also remain native acceptance checks, not claims of wire tests.

## AppImage updater integration

Linux `appimage-updater` exercises the production controller through controlled
helper processes: staged replacement, executable permissions, stable installed
path, clean outer-launcher environment and cancellation when media opens. It
checks observable completed output and cleanup, without testing upstream crypto.
Basic/Fusion shell tests cover the optional update action only in the empty
Open video state, its explicit install/dismiss actions and disabled actions
during an update. They also deliver stationary pointer events through the real
QML shell in CSD windowed, maximized and fullscreen states: controls/cursor must
hide after inactivity and return on movement. This regression failed against
the original CSD handler, which treated every hover update as activity.

Linux `appimage-update-ui` uses real Qt Widgets, explicit temporary settings and
a controlled helper process to cover Yes/No persistence, deferred and dismissed
questions, immediate checkbox changes, startup checks and dismissal. The Linux
UI receives the application's actual backing filename, preserving isolated
playback/fullscreen smoke settings; tests do not write the user's preferences.
AppImage packaging smoke checks the bundled helper/GnuPG,
and signed builds validate the expected signer and emit matching delta metadata.
A successful signed old-to-new update through the packaged helper is recorded
in the [updater delivery plan](plans/cross-cutting/2026-10-17-appimage-updates.md).
Hosted v1.4.0 release execution passed. Physical-desktop update/relaunch remains
a manual check; the user confirmed the cursor-hide fix on their desktop.

## Jellyfin V1 coverage

The `jellyfin` CTest crosses real Qt Network, browser/adapter/MediaSession and
native FFmpeg using loopback HTTP/range/TLS fixtures. It checks login/base path,
original-source GET/static stream resolution, exact 2-second keyframe preroll for a 2.5-second resume,
HTTP cancellation, final report item/session/position and ordering, explicit
watched ordering, authentication loss before new login, video-only buffering,
redirect credential isolation, untrusted-certificate rejection and diagnostic
redaction. Home cases verify bounded resume/recent queries, shelf command item
identity, fresh movie details, partial feed failure and auth clearing. QML shell
tests check CSD-safe control bounds, local/Jellyfin/direct-launch Back behavior,
login without a video viewport, and Hide Jellyfin entry/history/return navigation
without interrupting playback. `application-settings` covers visibility preference
round trips and invalid values; `settings-window` covers the non-modal top-level
window, Qt minimized-state handling, the shared Application tab, live editing,
color picker modality and platform-section ownership. Desktop checks should
confirm that playback remains interactive with Settings beside the player and
that reopening Settings requests focus on the intended tab. The inserted-widget
test does not execute Linux updater policy on Windows. Populated Basic/Fusion snapshots cover home
at 1280/800 px, movie/show/season galleries at 800 px, and compact season details
at 640 px, with synthetic artwork served through the real image provider.
Season fixtures inherit the show's backdrop using the server's parent image
fields; browser assertions and shell captures cover that path. Episode-page
headers retain the same 20 px gap before cards as season galleries
and identify the show above the season title.
Captures are written under `build/linux-debug/tests/ui-snapshots/`; no QML
warnings are accepted. Real-server artwork/error presentation and large-library
acceptance remain manual checks.
MediaSession tests verify pre-reset position snapshots on audio/presentation
failure. No real keyring or personal settings are mutated by these tests.

AppImage smoke additionally checks linked QtKeychain comes from the bundle,
runtime-loaded libsecret resolves, and the Qt TLS backend exists. It runs normal
packaged QML/A/V playback in the isolated runtime; this does not prove remote
playback or secure-store persistence.

User real-server acceptance remains pending: record server version; browse
show/season/episode artwork/descriptions and multiple pages; play SDR/HDR
originals with embedded tracks; resume and Play from start; close/reopen,
end-of-media watched policy, watched/unwatched, logout and orderly app quit.
Test saved-login restore/delete, failed/locked/missing keyring, and failed-sync
feedback explicitly. Windows/macOS dependency builds, packaged HTTPS and native
keychain behavior must be checked on those hosts, not on Linux. See
[Jellyfin](subsystems/jellyfin/README.md) and its
[delivery plan](plans/cross-cutting/2026-10-18-jellyfin-client.md).

The Jellyfin delivery's final serial run passed 40/41 CTests. The remaining
media-controls test failed before behavior on a sandbox AppArmor policy lookup;
the unmodified executable then passed on a disposable private D-Bus daemon
with test-only AppArmor integration disabled. No host policy was changed.
The final AppImage build/dependency/QML/A/V smoke passed. Exact commands and
capability skips are in the delivery plan; this is not native hardware evidence.


The Jellyfin header/navigation follow-up adds public browser-history scenarios
(Back/Forward, divergent visit, Home and auth reset), actual QQuickWindow thumb
button clicks, and Open/Jellyfin return checks. Compact header and illustrated
header-gap geometry are checked alongside Basic/Fusion populated screenshots.
The shell harness reuses the application palette. Native PresentationWindow
standard-key matching and browser Backspace editing remain manual acceptance;
emitting its command signals covers downstream routing only. See the
[delivery plan](plans/ui/2026-10-18-jellyfin-header-navigation.md).

Jellyfin logical-Up coverage distinguishes ancestor navigation from same-level
visit history. Home selections exercise real ancestor-array responses, grouped
views whose IDs differ from physical libraries, and a delayed ancestor reply
after media cancellation. Settings-window coverage asserts that Windows PQ rows
remain hidden on non-Windows platforms.

Shell tests compare main Open video/Jellyfin and Sign in button palettes to an
unparented stock control, catching unwanted inherited foreground overrides.
They also check stock spinner sizing during opening, preparation, seeking,
buffering and Jellyfin sign-in. With dark foregrounds inherited from a simulated
light desktop palette, all four indicators must use light Fusion and Basic
foregrounds on Linux and preserve inheritance elsewhere. These offscreen tests
do not verify native macOS animation or actual desktop rendering.
Hosted Windows additionally runs the shipped FluentWinUI3 style. Linux Basic/Fusion results
do not establish native Windows rendering. Jellyfin connection-refused coverage
checks a real failed TCP connection produces the Qt error category, not HTTP 0.
Installed Windows login/settings are user-reported working; detailed package
network/credential scenarios remain manual coverage.

`windows-token-store` (hosted Windows only) uses a unique disposable entry in
the actual PasswordVault backend. It covers missing reads, deferred callbacks,
write/read across store owners, overwrite, idempotent remove, and owner
destruction cancelling queued writes. Cleanup addresses only that test entry.
It does not validate installed AppContainer/AppSilo behavior. Combined secure
store/metadata error preservation is code-reviewed; no fake keyring failure
injection is introduced. The installed MSIX is user-reported working; the
individual save → restart → restore → logout cases are not separately recorded.


The shell's browser fixture also exercises card hover entry, press/leave/release
and re-entry with CSD enabled. This catches a full-window chrome observer hiding
hover from lower siblings. The shared app scrollbar test checks Windows
mid/dark against the approved muted scrollbar colors and compares non-Windows roles with an
unmodified stock ScrollBar. Hosted Fluent coverage exercises the actual shipped
style; installed Windows scrollbar appearance remains a manual check.
