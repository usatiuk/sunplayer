# Application shell

## Status

The application shell is a single-presentation-window Windows, Apple-Silicon
macOS, and native-Wayland host with a thin QML `AppShell`, default Player
page, and retained HDR Lab. It establishes
startup, object ownership, native presentation events, redirected Qt Quick
input, the active video-viewport boundary, and asynchronous continuous local
audio/video playback with a position/duration seek timeline. Playback volume
and the supported fullscreen display-blanking option persist across normal
restarts. The shared Application settings tab persists a default-off Hide Jellyfin
preference. `PresentationWindow` exposes its live value through WindowCommands;
AppShell owns visibility/navigation and the Jellyfin backend remains unchanged.
Linux updater controls reuse this tab. Active playback automatically inhibits display idle and idle system
sleep. One local file can be opened through the file dialog, a command-line or
Windows common-video association launch, or a native copy-only file drop. It
does not yet provide general structured errors or a user-facing support-report
interface. It now installs the shared Qt category logger and bounded
session-file sink.

Graphics details belong to
[../graphics/README.md](../graphics/README.md). The current diagnostic QML is
part of validating that subsystem rather than the accepted player interface.
The accepted page and viewport direction is documented in
[../ui/README.md](../ui/README.md).

## Accepted shell direction

Keep one native presentation window, one QML engine, and one redirected Qt
Quick scene. The application layer owns their lifetime and the top-level
connection to session services; page selection, viewport policy, and the
retained HDR Lab belong to the UI subsystem. Canonical playback/session state
does not live in the application window or QML page. Temporary raster-only
companion windows may cover unused displays, but they never become
presentation, graphics, media, or QML owners.

## Startup

Startup currently:

1. On Linux, fixes `QT_QPA_PLATFORM=wayland` before creating Qt application
   state. XCB and XWayland are not fallback paths.
2. Creates `QGuiApplication`, establishes the stable `usatiuk` / `SunPlayer`
   settings identity, parses command-line options, and installs the application
   logger.
3. Constructs one `ApplicationSettings` adapter owning the selected SettingsStore.
   Linux AppImage update consent and Jellyfin borrow that same instance, including isolated
   smoke-run settings. Its preference key and native UI belong to the optional
   Linux updater UI owner, not the shared playback settings model.
   Real-window smoke modes use a temporary explicit INI store instead.
4. Asks `GraphicsBackendFactory` to configure Qt Quick for D3D11 on Windows,
   Metal on macOS, or Vulkan on Linux.
5. Requests Qt dark appearance and selects FluentWinUI3 Quick controls on Windows;
   custom dark surfaces define their own text colors.
6. On Linux, inventories optional Wayland color/decorations capabilities and
   creates the window-scoped `QVulkanInstance`.
7. Constructs and shows one `PresentationWindow`, then enters the event loop.
   On Windows, native background erase paints black until that surface's first
   successful QRhi presentation; D3D owns the client area from then on. Before
   showing the window, SunPlayer makes a best-effort removal of Qt's extra
   `WS_POPUP` classification while preserving the ordinary native frame so
   Windows and third-party desktop managers treat it as a normal resizable
   top-level window. A native API failure is logged and leaves Qt's usable but
   less compatible classification intact.

One optional positional command-line path opens local media after construction;
additional paths are rejected instead of being silently ignored. Windows uses
that same path for ordinary packaged common-video file-association launches.
`--playback-smoke` is a narrow noninteractive verification mode for that path:
it requires two distinct video content revisions to reach the swapchain plus
continued live Cubeb audio-master clock progress, then exits with a process
result. `--fullscreen-smoke` uses the same production boundary to verify
normal/fullscreen and maximized/fullscreen transitions, restoration, continued
video and audio-clock presentation, native keyboard routing, and a background
double-click. These are test scenarios, not a general remote-control interface. The
fullscreen scenario is registered on Windows and run explicitly, non-gating,
on Linux. One clean direct run passes on macOS, but it is not registered while
live-desktop AppKit automation remains sensitive to concurrent input. There is no full
command-line model, single-instance policy, recent-file state, or application
service container.

Application logging is installed after `QGuiApplication` construction and
command-line parsing, but before Qt Quick backend selection, QML, graphics,
media, or window construction. Info and higher records are mirrored to a
bounded temporary session file by default. `--debug-log`,
`--log-file <path>`, and `--no-log-file` control the sink; Qt logging rules
remain available. Detailed policy and the observability roadmap live in
[../diagnostics/README.md](../diagnostics/README.md).

## Window ownership

`main()` is the top-level composition root. It owns one `ApplicationSettings`
adapter that outlives the presentation window and performs its final
synchronization during orderly shutdown. The adapter owns persistence and
validation but no mirrored observable state.

`PresentationWindow` composes the window-scoped runtime graph. Its
platform-neutral state owns:

* `PresentationOutputState`.
* `PresentationSettings`.
* `DiagnosticVideoSource`.
* `MediaSession`.
* `PlaybackPowerInhibitor`.
* `ActiveVideoSource`.
* `VideoViewportState`.
* `RhiPresentationEngine`.

On Linux, `LinuxWaylandWindowContext` is an explicit longer-lived dependency.
It owns the `QVulkanInstance`, selects the initial SDR surface contract, and
creates the native Qt window before the graphics engine is built. Qt can
deliver exposure and resize events synchronously during both native creation
and destruction, so `PresentationWindow` has explicit `Initializing`,
`Active`, and `Releasing` phases. Only `Active` forwards those events to the
engine. Teardown first enters `Releasing`, destroys the engine/domain and
display state, explicitly destroys the native `QWindow` surface, then lets the
window context destroy the Vulkan instance.

On Windows and macOS, the graphics engine is created before display observation attaches
to the native window because attachment may create the platform window and
deliver synchronous events.

`PlaybackPowerInhibitor` is a narrow, best-effort platform boundary. It acquires
one display-idle and idle-system-sleep inhibition while a media session is
`Opening` or `Ready` with active play intent, including buffering and playing
seek/recovery transitions. Pause, paused seeking, end, cancel, close, and error
release it. Reconciliation is latest-value and idempotent; the application does
not mirror playback state or treat a platform inhibition failure as a playback
failure. Windows uses paired display/system `PowerSetRequest` assertions, macOS
uses one `NSProcessInfo` user-initiated activity with display idle disabled, and
Linux asynchronously requests the XDG Desktop Portal `Suspend | Idle`
inhibition. Explicit user sleep actions remain operating-system policy.

The window requests the factory-selected Direct3D, Metal, or Vulkan surface type,
starts at 1100 × 760 logical pixels, has a 760 × 560 minimum, and uses the
title `SunPlayer`.

Qt remains the sole Wayland `wl_surface`, xdg-toplevel, Vulkan surface, and
managed-color surface owner. When the compositor does not advertise
xdg-decoration, a narrow `WindowChromeController` sets frameless mode before
native creation and exposes only public Qt move, resize, state, and close
operations to the in-scene QML chrome. It contains no Wayland, graphics, color,
or playback policy. Advertisement is treated as the ordinary server-
decoration happy path; the rare final-mode mismatch is documented rather than
mirrored through Qt-private state.

The Linux context also owns one private `WaylandWindowShadow`, only when CSD
is selected. It observes Qt's applied native state and manages a synchronized,
input-transparent SHM child below the opaque parent. It never changes body
geometry or commits the parent. Fullscreen, maximized and any tiled state hide
it; resize/scale changes update a two-buffer cache, and native-surface teardown
destroys the child first. Qt-private details remain inside `src/platform/linux`;
QML, shared presentation code and other platforms have no shadow API. See
[ADR 0034](../../decisions/0034-isolate-wayland-csd-shadows.md).

This direct ownership is intentionally simple for one window. Application-wide
services should only be introduced when a concrete subsystem needs shared
lifetime or coordination.

## Event routing

The native window translates:

* Exposure into first presentation and continuous frame handling.
* `UpdateRequest` into engine rendering.
* Resize and device-pixel-ratio changes into UI and viewport invalidation.
* Native surface destruction into swapchain teardown.

Windows `WM_ERASEBKGND` is the one pre-presentation exception to API-owned
client rendering. It fills black only until the presentation engine records a
successful frame for the current native surface. Qt still handles `WM_PAINT`
and exposure. Surface creation resets the boundary; resize, swapchain rebuild,
and graphics recovery on the same HWND do not. This avoids mixing GDI with the
D3D flip-model swapchain after presentation begins.

Mouse, wheel, and ordinary keyboard input are forwarded to the redirected
hidden `QQuickWindow`, including the complete native double-click event
sequence and its timestamp/device metadata. The visible native window handles
non-repeating F11/Escape, gated Space play/pause, and unmodified Left/Right
ten-second relative seek requests, including held-key repeat. Space remains
available while a user seek is opening. QML publishes whether a transient menu
or dialog owns the gated shortcuts and routes native relative-seek requests
through the same Player action as the transport buttons. The hidden Quick scene
has the same logical size as the native window.

`PresentationWindow` is also the single application-level media-open boundary.
The file dialog calls it from QML, startup calls it from `main()`, and a native
drop calls it from the visible window. An open request returns `AppShell` to
Player while QML remains the page and active-source-route authority.

The visible window accepts `DragEnter` and `Drop` only for exactly one valid
local URL with a nonempty local path and an available copy action. It always
answers with `CopyAction`, never move, and does not stat or canonicalize the
path on the GUI thread. This includes UNC URLs; `MediaSession` and FFmpeg own
the asynchronous open result. Multiple files, remote URLs, and move-only
offers are rejected. There are no hover regions, so drag-move/leave need no
application handling and the hidden Quick scene receives no partial general
drag model.

Qt Quick dialogs normally infer their parent from that hidden window. On
macOS, the file dialog explicitly uses the visible `PresentationWindow` as its
native sheet parent so opening media cannot materialize the redirected window
as a second blank toplevel. Windows and Linux leave the property unset, keeping
Qt's normal `QQuickWindow` parent and non-native fallback behavior. The rebuilt
macOS application is user-confirmed to open the native file sheet without the
second window. Qt has fixed the missing redirected-window resolution upstream;
the pinned 6.11.1 build still needs the explicit binding. Recheck both native
and forced non-native behavior before removing it during a Qt upgrade; the
investigation is recorded under `docs/research/`.

`PresentationWindow` is the sole fullscreen and native-cursor authority. Its
QML-facing commands ask Qt to enter or leave compositor-managed fullscreen and
remember only whether the prior non-fullscreen state was maximized. QML still
decides when idle playback should hide the cursor, while the real window
applies and reapplies that state after fullscreen transitions. Leaving
fullscreen restores normal or maximized state without custom geometry, native
window-style edits during the transition, display-mode switching, or exclusive
fullscreen. The one-time Windows startup correction remains part of the style
Qt saves and restores around fullscreen. Existing Qt resize, exposure, surface,
and QRhi paths handle the asynchronous change.

On Windows, a persisted QML command can ask `PresentationWindow` to blank the
other displays whenever it is fullscreen. The window then owns one opaque black
`QRasterWindow` per other `QScreen`; each is frameless, non-focusable, and tied
to the presentation window without an always-on-top hint. The set is destroyed
on fullscreen exit or when the command is disabled and rebuilt from Qt's
current screen list after movement or hotplug. The same code uses only public
Qt window APIs, but the capability and stored value remain unapplied on macOS
and Wayland until those native behaviors are validated.

The current forwarding is incomplete for a player shell. Touch, tablet, input
methods, accessibility, richer pointer semantics, and platform application
file-open events beyond the Windows argument launch remain deferred.

## State and settings

`PresentationSettings` contains HDR Lab presentation controls:

* Automatic or manual target peak.

The presentation engine consults the manual value only while
`ActiveVideoSource` is on its Diagnostics route. Player always takes the live
platform target, so retained lab experiments cannot alter ordinary playback.

`VideoViewportState` separately holds the active page's video rectangle in root
logical coordinates and its visibility. `AppShell` publishes either the Player
or HDR Lab viewport; the presentation engine consumes it without knowing page
types or QML layout. The engine further aspect-fits a known decoded display
ratio inside that layout rectangle.

`DiagnosticVideoSource` separately owns the pattern peak, diagnostic
tone-mapping switch, animation state and cadence, content revision, and
HDR-Lab-only renderer selection. It creates a new producer when the graphics
device is recreated or that diagnostic selection changes, keeping
source-specific state and producer choice out of the presentation engine.

`MediaSession` owns file-open state and a decoded-frame source.
`ActiveVideoSource` is the stable engine-facing router between that source and
HDR Lab. QML selects only the semantic Player/Diagnostics route; it never sees
native textures, producers, or backends.

`ApplicationSettings` also persists the default-enabled HDR10+ preference and
source HDR reference white (100–203 integer nits, default 100), and the
default-disabled Absolute PQ preference.
It also persists independent SDR/HDR tone-mapping algorithms and one shared
peak-detection preference, with defaults BT.2446A/Spline/on. One typed settings
value is owned by DecodedVideoSource; stored algorithm strings and detector
values are validated independently so an invalid entry preserves valid neighbors.
`DecodedVideoSource` owns their live values; the existing content-revision and
update-request path rerenders paused video when it changes.

`ApplicationSettings` persists playback volume, the supported fullscreen
display-blanking preference, and global subtitle appearance. It
owns one `SettingsStore` for the application lifetime. JellyfinBrowser and the
Linux AppImage consent UI borrow that same instance; no consumer reconstructs
storage from a path or format. Consumers own their keys, validation and defaults;
storage owns persistence and error classification.

The narrow interface supplies contains/value/setValue/remove/sync/status and a
diagnostic backend name. Removal covers an exact key and slash-delimited
descendants, preserving similarly named siblings. Values are scalar booleans,
numbers and strings; the first access/format failure stays observable.

Packaged Windows selects SDK `ApplicationData.Current.LocalSettings.Values`.
The Windows-only backend boxes/unboxes scalar values and logs operation/HRESULT
on failure without values. Its runtime owner outlives native objects; setters
persist immediately, so sync needs no additional flush. The unsuccessful
LocalFolder INI constructor is removed. No migration, registry fallback, dual
write, extra permission or dependency is added.

QSettings remains the implementation for unpackaged Windows registry, macOS
preferences, Linux XDG storage and explicit temporary INI test/smoke files, with
organization/system fallbacks disabled. Temporary credential intent is separate
from backend selection. See the
[settings-store delivery plan](../../plans/cross-cutting/2026-10-18-settings-store.md).
The user confirmed the installed Windows build works; the general report does not separately enumerate every restart/logout case.

Stored values are validated before the existing runtime owners receive them:
finite volume in `[0, 1]` goes to `MediaSession`, while display blanking is
applied only where the window exposes that capability. Subtitle enum strings,
opaque `#RRGGBB` colors, booleans, `0–1` opacity/position values, and `0.5–2.0`
scale values are validated independently before restoration into the
window-owned `SubtitleSettings`. Those owners remain the live sources of
truth; change signals write only dirty keys back to the adapter. Restore
defaults removes the complete `subtitles/appearance` group. Missing or invalid
values retain product defaults, and a corrupt or inaccessible store produces
one bounded warning without preventing playback. The shared store is explicitly
synchronized on orderly shutdown; QSettings batches writes, while LocalSettings
writes are synchronous and managed by Windows.

The application smoke modes retain a `QTemporaryDir` for the complete lifetime
of an explicit INI-backed adapter, so verification neither reads nor changes a
developer's native preferences. Mute, current media and position, track
selection, window geometry/state, current page, and HDR Lab controls remain
unpersisted. Player preferences, playback-session state, production
presentation policy, and short-lived diagnostic controls keep deliberately
different lifetimes.

## Errors and recovery

The shell has a narrow media-session error model. File-open, decoded-frame
import, and video-render failures become `MediaSession::Error` and hide the
Player viewport. Graphics code logs recoverable failures and performs bounded
recovery, while deployment, invariant, unsupported diagnostic-path, and
exhausted recovery failures may still terminate through `qFatal`.

The player still needs:

* Structured subsystem errors.
* Unified buffering, fallback, recovery, and fatal states beyond the initial
  continuous local-file pipeline.
* Logs and diagnostics that remain available after a playback-session failure.
* Stronger cancellation containment for uninterruptible sources and devices.

Introduce these with the playback and recovery slices that supply their real
state rather than as an empty global framework.

## Verification

The focused `application-settings` Qt Test uses only explicit INI files under
`QTemporaryDir`. It covers missing defaults, typed round trips, preservation of
unknown and independently written keys, strict value rejection, corrupt-file
recovery, deterministic access failure, and bounded warning behavior without
reading or modifying the host's native store. Shared-store regressions also
cover metadata/preference coexistence, missing defaults, scalar values, exact
and descendant removal, and preservation of similarly named siblings.

The real fullscreen smoke pre-seeds its temporary store before window
construction, verifies restored volume and capability-gated display blanking,
drives the writable volume property used by QML, and verifies both later
per-key writes. On unsupported platforms it also proves that the stored enabled
blanking value remains intact rather than being applied or overwritten.

Viewport, active-source routing, and media-session lifecycle have focused Qt
Test targets. A Qt Quick component target verifies root initial-property
handoff, all four initial Player states, cancel/retry/close command wiring,
Player/HDR-Lab route selection, and active-page viewport publication.
It also verifies the other-display blanking command's availability and
checked-state binding through the QML window-command boundary. Its ingress
coverage supplies a real fixture URL to `FileDialog`, proves that the exact URL
reaches the application command without a direct session open, and proves an
application open while HDR Lab is active returns the route to Player.
The pure `local-media-drop` target covers local paths, UNC paths, combined
copy/move offers, null/text/remote/empty/multiple payloads, and move-only
rejection without filesystem access.
The media-session target also drives the production playback-power policy
through a recording adapter. It verifies one acquire across opening, ready,
buffering, and playing seeks; release across pause, paused seeks, error, and
cancel; and reacquisition on resume or replacement playback. Native assertion
visibility remains a platform check: use `powercfg /requests` on Windows,
`pmset -g assertions` on macOS, and the desktop portal/session diagnostics on
Linux while moving between play and pause.
The 2026-08-18 Windows production playback run logged successful paired power-
request acquisition and release at media end. Administrator-only assertion
enumeration and pause/close-while-playing release remain manual checks, as do
the macOS and native GNOME/KDE portal boundaries.
The current Player executable has a registered no-window mode that loads its
packaged QML module with production type registrations. A Windows-only native
message probe verifies that the real presentation window paints its initial
client background black before first presentation. Another registered,
bounded application scenario opens a real audio-first A/V fixture through the
production FFmpeg and Cubeb paths, shows the native presentation window, and
waits for two distinct video content revisions plus continued live Cubeb
audio-clock progress. A native Windows file-drop scenario uses Qt's platform
event boundary to enter and drop one local URL while both copy and move are
offered; it requires copy acceptance and the exact session URL. A separate
process check proves two positional paths fail rather than opening only the
first. A second bounded real-window scenario verifies native
keyboard/gesture routing, fullscreen state/restoration, video
presentation after each transition, the framed non-popup HWND contract after
normal and maximized restoration, and an unchanged advancing cubeb audio epoch.
The initial Windows native-message probe verifies that same unowned,
non-child/non-popup, resizable/maximizable contract before show alongside its
black-background assertion. It also checks cursor hide/restore directly;
QML shell tests cover idle timing without gating fullscreen on pointer state.
The initial-window, playback and fullscreen scenarios passed on Windows
on 2026-12-18. On Linux, a prior video-only WSLg run verified
continued presentation and teardown once, while two attempts timed out on
cursor convergence. The current audio-bearing explicit run ended in an
unresolved buffer/configure protocol failure before its final assertion. WSLg
is not treated as native-GPU, managed-color, HDR, VAAPI, native Linux acoustic-
output, or route-change evidence. The scenarios exercise startup, single-file
ingress, initial playback wiring, and fullscreen; broader error, shutdown, and
installed-package activation scenarios remain future work.

On Windows, the fullscreen scenario enables display blanking and checks that
one non-focusable fullscreen companion appears on every other Qt screen, that
the presentation screen is skipped, and that the companions disappear after
both fullscreen exits. This proves the real native window lifecycle but not
black pixel coverage or live movement and hotplug; those require a physical
two-display check.

Repeated visible Windows cold starts in SDR and HDR desktop modes remain the
complete physical matrix that no compositor/DWM transient escapes the native
message regression boundary. The 2026-08-09 user check confirms the white
flash is gone in the current Windows desktop mode.

On Apple M2/macOS 26, the registered playback scenario passes through the real
Metal/MoltenVK presentation path and AudioUnit-backed clock, then exits
automatically. Focused subtitle and seek tests cover the shared application
services. A clean direct fullscreen smoke passes and interactive fullscreen is
user-confirmed working. Unlike-display/EDR transitions remain native
validation gaps, while repeatable live-desktop fullscreen automation is a test
gap rather than a product failure; packaging is a later phase.

When features arrive, use:

* Qt Test or Qt Quick Test for focused command, model, accessibility, and QML
  behavior.
* Actual-application scenarios for startup, open, drag/drop, fullscreen,
  errors, and clean shutdown.
* Native platform tests where injected Qt events cannot prove the behavior.

See [../../TESTING.md](../../TESTING.md).

## Native desktop media controls

PresentationWindow owns one build-selected NativeMediaControls adapter over
MediaSession. Linux publishes MPRIS root/Player through existing QtDBus; Windows
manually drives HWND-associated SMTC through SDK C++/WinRT; macOS uses public
MediaPlayer Now Playing/Remote Command centers. The adapter publishes title,
known duration/position, transport and supported seeking; Linux also exposes
effective volume. No paths, artwork probing, playlists or second player engine.

Release native controls before graphics/native-window/session teardown. Windows
also detaches on surface destruction and reattaches on creation. Callbacks
marshal to the Qt owner with in-flight lifetime protection. Desktop arbitration
is OS policy. Linux retries an unavailable bus on session changes; Windows
service failures retry on surface recreation. MPRIS preserves Playing during
play-intent holds and corrects position at hold/resume and actual jumps; shell
extrapolation during long holds is best-effort. Windows/macOS native builds and
interaction require host validation; see the
[delivery plan](../../plans/cross-cutting/2026-10-17-native-media-controls.md).

## Jellyfin ownership

The window owns one JellyfinBrowser and JellyfinPlaybackAdapter alongside
MediaSession, outside QML/graphics lifetimes. Typed constructor injection gives
the Quick scene its browser. Window close/application quit captures final
position before teardown and permits a bounded three-second report completion
window. Temporary INI smoke settings disable remembered-login restoration.
See [Jellyfin](../jellyfin/README.md) for service/credential/reporting contracts.
