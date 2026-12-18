# Dependency findings — 2026-12-18

Source and tag inspection plus initial Windows capture evidence. See the
[session tracker](../plans/cross-cutting/2026-12-18-dependency-upgrades.md)
and [presentation contract checks](2026-12-18-presentation-contracts.md).

## Qt: which HDR bug?

The [October investigation](2026-10-18-qt-issues.md) left release inclusion
open. The [6.12.1 backport](https://github.com/qt/qtbase/commit/0687bbf420aef07a96973f278d76b7601acdcfcd)
is in the 6.12.0 → 6.12.1 comparison. In the actual
[tagged DXGI helper](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qdxgihdrinfo.cpp),
a window with a native handle uses `MonitorFromWindow` and matches the
output's monitor handle. Without one it still uses scaled geometry. This
addresses false SDR detection on mixed-DPI desktops, not arbitrary HDR
failure: enumeration is still limited to the supplied adapter. It does not
explain October's fullscreen-from-maximized test timeout.

## Dolby Vision: two new building blocks, not a player feature

* [libplacebo v7.387.0](https://github.com/haasn/libplacebo/blob/v7.387.0/meson.build)
  adds residual metadata (366), `pl_frame.enhancement_layer` (367), and
  changes pivot and NLQ units (387). The [renderer contract](https://github.com/haasn/libplacebo/blob/v7.387.0/src/include/libplacebo/renderer.h#L540-L545)
  requires a second, fully described frame plus active nonlinear inverse
  quantization on the base frame. The [libav adapter](https://github.com/haasn/libplacebo/blob/v7.387.0/src/include/libplacebo/utils/libav_internal.h)
  maps metadata; its deprecated support predicate always returns true. Neither
  that predicate nor a Dolby Vision badge proves residuals reached the image.
* SunPlayer maps one retained frame via `pl_map_avframe_ex` or native
  D3D11/Metal plane views with `pl_map_avdovi_metadata`. It does not supply
  that second picture. `FfmpegVideoPacketDecoder.cpp`'s narrow Profile 8.1
  HDR10 compatibility check explicitly excludes an enhancement layer. Do not
  relax it to implement Profile 7.
* [FFmpeg 9.0 introduced](https://github.com/FFmpeg/FFmpeg/blob/n9.1/Changelog)
  [`dovi_split`](https://github.com/FFmpeg/FFmpeg/blob/n9.1/doc/bitstream_filters.texi#L127-L153);
  it is absent from n8.1.4. For interleaved HEVC, `bl_rpu` retains the RPU
  with the base and `el` unwraps enhancement data. Default `bl` discards
  both RPU and enhancement. This is packet processing, not paired decode.
  Separate tracks are a different input case.
* Production reference: mpv separates [demux splitting](https://github.com/mpv-player/mpv/blob/af46702b0501c33c3affee36bd0b2ea871528b83/demux/dovi_split.c),
  [presentation-time pairing](https://github.com/mpv-player/mpv/blob/af46702b0501c33c3affee36bd0b2ea871528b83/filters/f_enhancement_pair.c)
  and [GPU mapping](https://github.com/mpv-player/mpv/blob/af46702b0501c33c3affee36bd0b2ea871528b83/video/out/gpu_next/video.c).
  Reuse the responsibilities, not its filter graph.

## Build and maintenance

* On a clean checkout of `275f7dea27924cdd34ab2e6c20e448b6bc4fab65`
  (7.387.0), `git apply --check` accepted our Win64 allocator patch. That
  checks context, not alignment at runtime. Comparing [third-party gitlinks](https://github.com/haasn/libplacebo/tree/v7.387.0/3rdparty)
  against the overlay, Vulkan-Headers changes from `450bd223` to
  `74d8a6cb930c68ef617b202c3ff3c59d919e086b`; Jinja, MarkupSafe and
  fast_float match. API 362's scRGB enum is not a reason to change our
  reference-white conversion. API 377 changes Vulkan queue synchronization
  opt-in; review imported-device locking, not just compilation.
* [FFmpeg 8.1.4](https://github.com/FFmpeg/FFmpeg/blob/n8.1.4/Changelog)
  includes HEVC hardware tile-limit checks, MOV leak fixes and audio
  skip-sample handling. It is the same-major maintenance option if 9.1
  stalls, not a prerequisite for 9.1.
* Compare the [previous baseline](https://github.com/microsoft/vcpkg/blob/9d7f79f56ae1a9b4704d6a7fb8237e347a974133/versions/baseline.json)
  with [97085b00](https://github.com/microsoft/vcpkg/blob/97085b00efdb109e522b6a19ee6261358b3a7b31/versions/baseline.json):
  FFmpeg 8.1.2#3 → 9.1#3, libass 0.17.5 → 0.17.5#1, LittleCMS
  2.19.1#1 unchanged, HarfBuzz 14.2.1#2 → 15.1.0#1, FreeType 2.14.3 →
  2.15.0. Overlays shadow registry updates. The [new port](https://github.com/microsoft/vcpkg/blob/97085b00efdb109e522b6a19ee6261358b3a7b31/ports/ffmpeg/portfile.cmake#L469-L492)
  supplies Schannel and SecureTransport without OpenSSL, removing our sole
  local customization (explicit Apple TLS), **only with
  networking enabled**. [avformat alone](https://github.com/microsoft/vcpkg/blob/97085b00efdb109e522b6a19ee6261358b3a7b31/ports/ffmpeg/vcpkg.json)
  does not request it with defaults off.
* The [registry libass port](https://github.com/microsoft/vcpkg/blob/97085b00efdb109e522b6a19ee6261358b3a7b31/ports/libass/portfile.cmake#L23-L27)
  now disables libunibreak unless selected. The macOS triplet only needs
  to choose CoreText and disable fontconfig.
* The installed Qt SDK has the same `avcodec-63`, `avformat-63`, `avutil-61`
  and `swresample-7` DLL names as vcpkg. `windeployqt` [scans executable imports](https://github.com/qt/qtbase/blob/v6.12.1/src/tools/windeployqt/main.cpp#L1907-L1926)
  even without Qt Multimedia. Its [FFmpeg exclusion](https://github.com/qt/qtbase/blob/v6.12.1/src/tools/windeployqt/main.cpp#L1266-L1314)
  prevents SDK copies competing with vcpkg in build and install trees.
  No wrong DLL was observed; all four staged Debug hashes matched vcpkg.
* [cubeb diff](https://github.com/mozilla/cubeb/compare/ef47ae581df7c2f76058d554b3edde17f9ee7cba...a68c2574424a06f2058936b3e9aaca0c6cc655d3):
  WASAPI default-device handling and mixing across channel counts changed.
  Worth a separate device trial for our stereo stream, not evidence that
  application-level audio error recovery is solved.

## Migration review and remaining pins

* The new FFmpeg 9.1#3 port retains the configuration-specific import
  variables SunPlayer uses. The 8-only pkg-config checks apply to Linux,
  not Apple. No removed FFmpeg API used by this player was identified in
  the header review. avformat/avcodec/avutil/swresample majors move from
  62/62/60/6 to 63/63/61/7. Compare runtime and headers, not only CMake
  discovery. Retain the old fixture generation provenance.
* The [old adapter](https://github.com/haasn/libplacebo/blob/v7.360.1/src/include/libplacebo/utils/libav_internal.h#L951-L977)
  gated Dolby mapping on `disable_residual_flag`. The [new adapter](https://github.com/haasn/libplacebo/blob/v7.387.0/src/include/libplacebo/utils/libav_internal.h#L1011-L1068)
  can reshape the base even in the absence of the enhancement picture.
  HDR10+ histogram fallback also changed. The [new dynamic target](https://github.com/haasn/libplacebo/blob/v7.387.0/src/shaders/colorspace.c#L1980-L2040)
  can split compression between the curve and exposure when scene average
  is available. Compare the authored-curve SDR fixture (old expectation
  0.886 ±0.025) before revising any capture oracle. Do not equate upgrading
  a library with bit-identical output. Linux alone imports a QRhi Vulkan
  device and stays on 360; macOS creates its own libplacebo Vulkan device.
* The [cubeb tree](https://github.com/mozilla/cubeb/tree/a68c2574424a06f2058936b3e9aaca0c6cc655d3)
  still includes GNUInstallDirs too late for its public include interface;
  the install patch applies. The GitHub archive hash was recomputed. Keep
  native WASAPI/AudioUnit and the existing Speex licensing inputs.
* The [MoltenVK](https://github.com/KhronosGroup/MoltenVK/releases/tag/v1.4.2)
  1.4.2 and [libass](https://github.com/libass/libass/releases/tag/0.17.5)
  0.17.5 pins match the stable tags inspected. LittleCMS has a
  [2.20 tag](https://github.com/mm2/Little-CMS/tree/lcms2.20), but the
  selected registry supplies 2.19.1#1. No new overlay for a version alone.
* QtKeychain release tags no longer have a leading `v`. The macOS overlay
  shadows registry 0.18.0. Its [default data-protection migration](https://github.com/frankosterfeld/qtkeychain/blob/0.18.0/ReadMe.md#data-protection-keychain-on-macos)
  depends on signing and entitlements; development and signed builds can
  see different entries. The [changelog](https://github.com/frankosterfeld/qtkeychain/blob/0.18.0/ChangeLog)
  also notes Qt 6 by default and job-lifetime fixes. Keep 0.15.0 until
  existing-token read/delete and signed/unsigned migration can be tested.
  Windows uses PasswordVault, not this overlay.
* The baseline includes Shaderc 2026.2, SPIRV-Tools/Headers 1.4.363.0,
  zlib 1.4, libpng 1.6.59#1 and FriBidi 1.0.18. The Windows-only shared
  SPIRV-Cross C overlay is independent (1.4.350.1); newer
  [SDK tags](https://github.com/KhronosGroup/SPIRV-Cross/tree/vulkan-sdk-1.4.370.0)
  exist. The upstream D3D11 build requires the shared C interface, not
  matching SDK release numbers. No extra shader-compiler migration in this
  batch. Verify resolved packages and license notices in the actual build.

## Windows Debug captures

The full December 18 CTest run and an isolated rerun of the three failing
Qt Test rows produced identical D3D11 offscreen results. These are linear
texture values, **not** screen measurements or a test of DXGI output selection.

| `FfmpegFirstFrameTest` row | Expected | Actual |
| --- | --- | --- |
| `hdrInputAcceptance:static-pq` | 0.983887, 1.95215 (±0.01) | 1.00293, 1.97656 |
| `hdrInputAcceptance:hdr10plus` | 0.886 ±0.025 | 0.504395 |
| `absolutePqPhysicalOutput:pq` | 0.625 ±0.02 in each channel | 0.60498 in each channel |

### Static and absolute PQ

The [source fixture](../../tests/fixtures/media/hdr10-pq-hevc.toml) has a
0.005-nit mastering black and 1000-nit peak. The test target has zero black.
[7.360.1](https://github.com/haasn/libplacebo/blob/v7.360.1/src/colorspace.c#L812-L814)
ignored the PQ minimum; [7.387.0](https://github.com/haasn/libplacebo/blob/v7.387.0/src/colorspace.c#L875-L923)
retains it. A fitting peak alone no longer implies an
[identity map](https://github.com/haasn/libplacebo/blob/v7.387.0/src/tone_mapping.c#L65-L76).

Temporary D3D11 probes varied one input at a time. At 6× headroom, removing
only the source floor reproduced all four stripped-metadata patches exactly
(0.247192, 1.002930, 1.976563, 4.941406). Removing primaries or MaxCLL alone
left the tagged result unchanged. The [spline](https://github.com/haasn/libplacebo/blob/v7.387.0/src/tone_mapping.c#L560-L608)
predicts 0.98443 and 1.95317 for the two tagged midtones.

In the absolute test, limited-range code 450 represents 50.18846 nits.
Black compensation predicts 0.60554 scRGB; the capture was 0.604980.
Matching the black points or removing the mastering minimum gave 0.626465,
consistent with 80 nits per unit. To test scaling and peak fallback separately
from compensation, compare a MaxCLL-only frame with an untagged frame, and
keep the original tagged frame for a separate black-point check.

### HDR10+ to SDR

The [first scene](../../tests/fixtures/media/hdr10plus-scenes.json) supplies
1000 nits average and 3200 nits maximum MaxSCL. Even with peak measurement
disabled, [7.387.0](https://github.com/haasn/libplacebo/blob/v7.387.0/src/shaders/colorspace.c#L1972-L2037)
uses the authored average to choose a 477.4603-nit virtual target for the
100-nit SDR test. For authored luma code 723 the
[adapted ST 2094-40 curve](https://github.com/haasn/libplacebo/blob/v7.387.0/src/tone_mapping.c#L307-L415)
gives 241.027 nits. Applying exposure (100/477.4603) and dividing by 100
predicts 0.504811. [7.360.1](https://github.com/haasn/libplacebo/blob/v7.360.1/src/shaders/colorspace.c#L1635-L1667)
used the SDR target directly.

| Frame zero, left to right | Patch 1 | Patch 2 | Patch 3 | Patch 4 |
| --- | ---: | ---: | ---: | ---: |
| API 360 scalar prediction | 0.118621 | 0.392108 | 0.619196 | 0.885629 |
| API 387 scalar prediction | 0.028142 | 0.116906 | 0.220346 | 0.504811 |
| API 387 D3D11 capture | 0.028137 | 0.116882 | 0.220337 | 0.504395 |

Clearing only the average fields raised the brightest patch to 0.874512;
removing only the authored curve lowered it to 0.419434. Both inputs matter.
The predictions use authored codes, not a new decode or fitted GPU values.
The [fixture test](../../tests/integration/video/tst_FfmpegFirstFrame.cpp)
now checks these four API-specific references without wider tolerances or
changes to SunPlayer's normalization. All three rows passed on D3D11.

### Dolby selection with concurrent HDR10+

The [FFmpeg bridge](https://github.com/haasn/libplacebo/blob/v7.387.0/src/include/libplacebo/utils/libav_internal.h#L349-L408)
imports MaxSCL, scene average and the authored curve. HDR10+ percentiles can
also populate CIE Y. [Dolby mapping](https://github.com/haasn/libplacebo/blob/v7.387.0/src/include/libplacebo/utils/libav_internal.h#L1037-L1067)
overwrites CIE Y only with a Level 1 block; it does not erase the other
family's fields. The [shader](https://github.com/haasn/libplacebo/blob/v7.387.0/src/shaders/colorspace.c#L1972-L2011)
uses scene maxima and averages independently of the nominal metadata selector.

On D3D11, adding HDR10+ to the same Profile 8.1 picture changed its SDR
readback **with Dolby selected**, even with measurement off. Both the
1000-nit and zero-average cases failed, so removing only the average would
not suffice. Requiring actual L1 provenance and clearing inactive dynamic
fields on the render copy restored byte-identical readbacks in both cases.
The [policy](../decisions/0028-prefer-hdr10plus-on-compatible-dual-format-video.md)
and retained FFmpeg frame are unchanged. Static selections also discard
stale CIE Y; [equal luminance endpoints](https://github.com/haasn/libplacebo/blob/v7.387.0/src/colorspace.c#L896-L916)
are invalid rather than an instruction to infer a 10000-nit peak.

## Windows fullscreen trace

The original smoke scenario required both hidden-cursor intent and
`Qt::BlankCursor` before sending F11 and again on entry. The
traced window was foreground, visible, exposed and normal with advancing
audio. [PlayerPage](../../src/app/pages/PlayerPage.qml#L405) armed its idle
timer at media time 644 ms. The first poll saw one presentation at 2715 ms,
leaving 2285 ms of playback, less than the 2400 ms idle interval. The timer
never fired. No further control reveal occurred before EOF pinned the controls
and stopped the timer at 5000 ms. This is consistent with delayed GUI timer
startup; the trace does not measure the first timer tick. No mouse movement
was needed to reproduce the failure. A longer deadline cannot restore
advancing audio after EOF.

October's stage 6 failure was separate. The synthetic double-click at
`(40,40)` could overlap the [Back button](../../src/app/AppShell.qml#L195)
when controls were visible. Delivery to that button was not confirmed.
The [revised smoke](../../src/app/main.cpp) sends native client-center
coordinates and no longer waits for idle. It passed in 4.69 s with the
original five-second A/V fixture and 20 s deadline. The initial-window
test independently verified Qt cursor state on the unshown window; idle and movement
remain covered by the [shell](../../tests/integration/ui/tst_AppShell.cpp).