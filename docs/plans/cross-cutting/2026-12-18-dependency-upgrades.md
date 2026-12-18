# Dependencies and presentation fixes — 2026-12-18

Single session tracker. The requested delivery combines the five upgrades;
no intermediate FFmpeg 8 / libplacebo 387 release. Checkmarks track edits,
not runtime acceptance. See [dependency research](../../research/2026-12-18-dependency-upgrades.md)
and [presentation research](../../research/2026-12-18-presentation-contracts.md).

## Implementation

- [x] Windows/macOS Qt 6.12.0 → 6.12.1, including private APIs, Windows CI
  kit, source, paths and cache identity. No custom Windows swapchain probe.
- [x] libplacebo 7.360.1 → 7.387.0: overlay, matching Vulkan-Headers,
  Windows DLL imports and config, macOS pkg-config, dependency test. Keep
  the alignment patch and existing D3D11 and Vulkan/MoltenVK backends.
- [x] Move vcpkg baseline to `97085b00efdb109e522b6a19ee6261358b3a7b31`.
- [x] Move to registry FFmpeg 9.1#3 with `network`, remove copied port,
  check ABI, native TLS, protocols and `dovi_split`. No FEL playback claim.
- [x] Refresh cubeb overlay to `a68c2574424a06f2058936b3e9aaca0c6cc655d3`.
- [x] Wayland: keep perceptual intent, no named compositor checks. Use
  round(203 × headroom) limited by PQ for optional mastering luminance
  and bound final BT.2020 components to match. Retire gamut-union metadata.
- [x] Metal: declare sRGB SDR and extended-linear sRGB EDR explicitly,
  including backing profile changes and transitions back to SDR.
- [x] Linux: Qt ≥6.10.2 including 6.11 and 6.12; mirror QRhi HDR10 selection
  and require pass-through on that exact format. Retain system FFmpeg 8
  and libplacebo 360, existing SDR/WCG SDR behavior and Wayland-only scope.
- [x] Review changes and update current docs, decisions and deferred work.
  Independent dependency, color-contract and simplicity/test reviews found
  a 4× PQ fixture needing an explicit bound and a redundant working-peak
  helper; both fixed. Documented whole-nit rounding and metadata changes
  rather than adding compositor-specific logic or weakening image tests.

## Verification

- [x] Installed Windows Qt 6.12.1 SDK and sources located. Allocator and
  cubeb include-path patches apply to the pinned upstream sources.
- [x] Changed C++/Objective-C++ ranges pass VS clang-format dry run;
  `git diff --check` passes. These are source checks only.
- [x] Windows visual smoke check (2026-12-18): the user reports that the
  initial run looked correct on both HDR and SDR displays. This does not
  establish mixed-DPI transitions, actual swapchain formats or measured luminance.
- [x] Windows: resumed the user's existing `cmake-build-debug` after CLion
  configuration. CLion 2026.3 CMake/CTest 4.4.2, Ninja, MSVC 14.52.37025,
  Qt 6.12.1. The `x64-windows-clangcl` install records FFmpeg 9.1#3
  (avcodec, avformat, network, swresample, zlib), libplacebo 7.387.0
  (D3D11), cubeb 2026-12-09, libass 0.17.5#1, FreeType 2.15.0,
  HarfBuzz 15.1.0#1, FriBidi 1.0.18, Shaderc 2026.2 and zlib 1.4.
- [x] Windows Debug incremental build and `all_qmllint` completed outside
  the sandbox using the configured CLion tools and `-j 6`. Lint exited
  successfully with 136 `renamed-type` diagnostics and one `missing-property`
  (`PlayerPage.qml:1130`, `windowChrome.fullscreen`).
- Initial Windows CTest: 40/42 passed in 239.32 s. Dependency checks, D3D11
  compositor capture, cubeb, Jellyfin and all QML shell targets passed.
  Nine individual Qt Test cases skipped: six non-Windows cases, a missing
  mapped drive, and two explicitly disabled MediaSession cases.
  Local logs in `cmake-build-debug`: `session-build-native.log`,
  `session-lint.log`, `session-ctest.log`, `session-full-results.log`.

- [x] `application-fullscreen`: initial suite and standalone rerun both timed
  out at stage 0 **before F11**, with 272 and 288 presentations respectively.
  A [traced run](../../research/2026-12-18-dependency-upgrades.md#windows-fullscreen-trace)
  isolated the cursor gate: only 2285 ms remained at first poll and the
  2400 ms timer never fired before EOF. Manual fullscreen works per user.
  Removed both cursor gates, moved the double-click to client center and
  retained the fixture, deadline, presentation, audio and blanking checks.
  QML shell tests cover idle; the initial-window probe now checks cursor
  hide/restore. Both window tests passed in isolation (0.37 s and 4.69 s).
- [x] `ffmpeg-first-frame`: three failed rows reproduced with identical
  values in isolation (`session-hdr-repro.log`). [Metadata probes and scalar predictions](../../research/2026-12-18-dependency-upgrades.md#windows-debug-captures)
  isolate API 387 black compensation and authored scene-average exposure.
  MaxCLL-only controls separate peak fallback and absolute scaling from
  tagged black. All four HDR10+ patches use predictions for API 360/387.
  All three rows passed in isolation without tolerance or renderer changes.
  HLG, Dolby 8.1 and hardware H.264/P010 imports passed in the full run.
- [x] Removed temporary probes and rebuilt the normal Debug player and
  checked the first-frame test target. Local `session-investigation/` logs:
  `variants.log`, `fullscreen-gates.log`, `restore-build.log`,
  `fixes-window.log`, `fixes-hdr.log`.
- [x] After the initial fixes, 42/42 passed in 237.10 s. The fullscreen
  smoke passed in 3.92 s on two screens with WASAPI. The combined
  `ffmpeg-first-frame` test took 117.33 s against a 120 s deadline.

## Review and parallel verification

- [x] Independent correctness, architecture, packaging, simplicity and
  coverage reviews, followed by focused re-review. Reproduced the
  [dual-format metadata leak](../../research/2026-12-18-dependency-upgrades.md#dolby-selection-with-concurrent-hdr10)
  before fixing it. Both Dolby comparisons now pass byte-for-byte
  (`dual-before.log`, `dual-after.log`). Reject degenerate source ranges
  and check the original black point before applying the fallback peak.
- [x] Consolidated Qt discovery and Windows CI pins. Excluded Qt's FFmpeg
  copies from both deployment steps; all four staged Debug DLL SHA-256
  hashes matched vcpkg (`review-final-dll.log`). Removed a duplicate libass
  Meson option. Added an 8× sample to the shared PQ clip test and forced
  both Metal layer properties stale. No new SDR WSI workaround without
  [native evidence](../../DEFERRED.md#wayland-sdr-fallback-after-hdr-rejection).
- [x] Post-review serial run: 41/42, only `ffmpeg-first-frame` timed out
  at 120.06 s after the D3D11 NV12 case, before P010 completed. Split the
  executable into twelve independent CTest registrations. No deadline or
  tolerance increases. Compared `-datatags` with CTest JSON: all 45 Qt
  cases selected exactly once. `-j 6 -R '^ffmpeg-video-'` passed in 34.61 s
  including the existing timeline unit test. The longest group was
  reference-white at 30.23 s. Logs: `review-final-ctest.log`, `video-tags.log`,
  `split-ctest.log`, `parallel-inventory.json` under `session-investigation/`.
- [x] Final Windows Debug build, QML lint (same warnings) and CTest `-j 6`:
  **53/53 passed in 62.08 s**, including fullscreen (4.71 s) and required
  D3D11VA NV12 and P010 import. The 45 video results match `-datatags`
  exactly; the suite retained the same nine Qt Test skips. See
  `parallel-{build,lint,ctest,results}.log`. The speed comparison includes
  both the split and parallel scheduling; plain CTest can still run serially.

## AppImage tool refresh

[CI on 16a5911](https://github.com/usatiuk/sunplayer/actions/runs/50376793760)
passed the Ubuntu build and tests. The separate Docker builder rejected two
changed continuous-release assets before compiling SunPlayer. Both were
published by the upstream GitHub Actions bot:

* [linuxdeploy](https://github.com/linuxdeploy/linuxdeploy/commit/07333c6e942c7d71782b66be924c5d867f9dfdfc):
  x86-64 asset 817816807, updated December 1.
* [appimagetool](https://github.com/AppImage/appimagetool/commit/11d54c9acc7f246df1398050a4b880314ac76862):
  x86-64 asset 715388534, updated November 6.

Downloaded all six tools from the Dockerfile URLs and verified each against
GitHub's asset digest. Only those two pins changed. `sha256sum --check`
passed for all six; the builder still rejects unexpected downloads.

## Remaining verification

- [ ] Verify Release/MSIX dependency closure, notices and installed playback.
- [ ] Exercise SDR/PQ, HLG, HDR10+, Dolby 8.1 and Profile 7 without EL,
  scene changes, subtitles, seek, hardware import and software fallback.
  Confirm native TLS with trusted and untrusted HTTPS, range seeks and
  cancellation, and font shaping with the new registry baseline.
- [ ] Windows: move between different-scale HDR/SDR monitors on one adapter;
  verify actual format, luminance, fullscreen and HDR toggles. Compare
  stereo/multichannel WASAPI endpoints, default-device changes during play
  and pause, unplug, clock continuity, seek and teardown.
- [ ] macOS: build with updated static dependencies; run Metal declaration
  test, verify ColorSync transitions, VideoToolbox imports, shared GPU
  timeline, CoreAudio device changes and native playback.
- [ ] Linux: run dependency/format, Wayland policy, compositor capture and
  AppImage checks; exercise Qt 6.10.2 and 6.12, real managed HDR with and
  without optional mastering, live white changes, SDR/WCG SDR transitions,
  UI and subtitle highlights. Capture is not physical output evidence.

## Not part of this delivery

No display overrides, intent negotiation, compositor workarounds, Windows
swapchain introspection, new wide-gamut modes, new audio recovery, general
color refactor or FEL decoder. A future FEL change needs a rights-cleared
sample with known residuals, split and paired decode within existing seek
generations, bounded retention through GPU completion, missing/corrupt EL
handling, MEL/8.1 controls and reference-pixel evidence. If a dependency
blocks delivery, revert its associated recipe, ABI checks and packaging
together, never mix old and new binaries.
