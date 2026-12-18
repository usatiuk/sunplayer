# Presentation contracts — 2026-12-18

This records the supplied ChatGPT discussion, the checks made against upstream
source and the narrower decisions for the [session](../plans/cross-cutting/2026-12-18-dependency-upgrades.md).
Source inspection explains possible behavior, not a reproduction on a monitor.
The discussion changed direction several times; alternatives below are not
additional requirements.

## Output modes, not source formats

Keep one signed FP16 linear BT.709/D65 composition. Video mapping, dynamic
metadata selection, peak detection, the existing `(L−B)/(C−B)` normalization,
subtitle light and UI blending precede the final output conversion. Do not
move the normalization hook to the compositor: the mapped target and retained
texture would then need to carry the corresponding scale and offset together.
Use the already resolved presentation target's SDR scale in the frame.

| Output | Windows | macOS | Wayland |
| --- | --- | --- | --- |
| HDR | Linear scRGB, white = desktop white / 80 | Extended linear sRGB, white = 1, current EDR headroom | BT.2020 PQ, white = 203, compositor maps to desktop white |
| SDR | Existing sRGB path | Explicit sRGB, EDR off | Managed gamma 2.2 or unmanaged piecewise sRGB |
| WCG SDR | No new FP16 eligibility path | No new EDR eligibility path | Existing explicit display primaries and gamma 2.2 at 1× |

For 150-nit white and 600-nit peak, H=4. The Windows signal is 1.875/7.5,
the EDR equivalent is 1/4 (not a claim that AppKit reports absolute nits),
and the PQ signal represents 203/812 nits. They are different coordinates
for the same ratio. Do not replace 203 with live desktop white, add physical
ICC conversion, or use movie metadata to describe a composed application.
See the [earlier platform audit](2026-10-22-native-color-presentation-contracts.md).

## Wayland: feedback, buffer description and monitor output are distinct

The [color-management protocol](https://gitlab.freedesktop.org/wayland/wayland-protocols/-/blob/main/staging/color-management/color-management-v1.xml)
lets the client follow preferred parametric feedback and independently
describe its own buffer. SunPlayer trusts preferred target luminance, white
and primaries. These are not measurements. Mastering luminance requires the
advertised mastering-display-primaries feature, not an accompanying explicit
primaries request. When omitted, mastering primaries default to the encoding
primaries. MaxCLL and MaxFALL of a source movie cannot describe a tone-mapped
composition with overlays. No measured output light levels are available.

### Why change the old declaration?

The former `waylandCompositionVolume()` approximated the union of video and
sRGB overlays. A white-point comparison tighter than EDID quantization could
substitute the whole 10000-nit transport: D65 (0.3127, 0.3290) versus
(320/1024, 337/1024) already exceeds 0.00001 on both axes. Positive matrix
coefficient sums can also push a conservative component estimate above the
nominal peak. This was an intentional bound, not proof that the pixels were
wrong. Relaxing the tolerance would leave the underlying mismatch.

Keep perceptual intent and `(0,10000,203)` encoding. Use the same rounded
whole-nit peak `round(203 × H)` for optional mastering luminance and the final
linear BT.2020 clamp after combining all layers. H is limited to 10000/203.
Omit mastering primaries and content light levels. The portable bound applies
even without mastering support and also to HDR Lab. Signed working values
remain untouched before conversion. This trades possible clipping of saturated
highlights and small above-H black-normalization excursions for a predictable
bound. Preserve asynchronous description lifetime and matching buffer commit.
See [ADR 0033](../decisions/0033-keep-wayland-hdr-mastering-optional.md).

### KWin 6.8.0: plausible second mapping, not a confirmed SunPlayer failure

* [DRM output](https://github.com/KDE/kwin/blob/v6.8.0/src/backends/drm/drm_output.cpp#L500-L535)
  can use a peak override, EDID or 800-nit default, native primaries and
  brightness-adjusted white. This is one path, not a guarantee of calibrated
  values. [Wayland](https://github.com/KDE/kwin/blob/v6.8.0/src/wayland/colormanagement_v1.cpp#L281-L333)
  prefers MaxCLL, then mastering maximum, then transfer maximum; implausible
  metadata above 10000 has a separate fallback. Omitted mastering primaries
  inherit the container.
* [GL uniforms](https://github.com/KDE/kwin/blob/v6.8.0/src/opengl/glshader.cpp#L533-L543)
  scale source peak by destination/source reference white. 812 × 150 / 203
  yields 600. A 10000 declaration would instead suggest about 7389. The
  [GL shader](https://github.com/KDE/kwin/blob/v6.8.0/src/opengl/colormanagement.glsl#L168-L196)
  applies a modified Reinhard curve to ICtCp intensity above its threshold.
  The supplied 4000→600 example (203→about 112 with equal 203 whites)
  illustrates midtone reduction, not a measured brightness result.
* [Core pipeline](https://github.com/KDE/kwin/blob/v6.8.0/src/core/colorpipeline.cpp#L90-L114)
  checks transformed white, perceptual intent and a 1.001 factor; GL uses a
  1.01 factor. Rounding is not a guarantee of bypass. At 302/200, 306.53
  rounds to 307 and scales back to ~302.46, above 302 × 1.001. No vendor
  threshold or correction is encoded in the player.

### Mutter 50.7 / 51.2

* [50 NEWS](https://github.com/GNOME/mutter/blob/50.7/NEWS) includes v2 color
  management, `sdr-native` and disabling tone mapping on HDR outputs. 50.4
  added monitor mastering metadata and 50.5 fixed SDR desaturation in HDR
  and non-EDID profile generation. [51 NEWS](https://github.com/GNOME/mutter/blob/51.2/NEWS)
  also covers Night Light without GAMMA_LUT, and 51.2 preserving color mode
  and RGB range on configuration copies. These are distinct from a change
  in the preferred image description.
* [PQ defaults](https://github.com/GNOME/mutter/blob/51.2/clutter/clutter/clutter-color-utils.c#L114-L120)
  are 0.005/10000 with reference 203 before adjustments. The [feedback writer](https://github.com/GNOME/mutter/blob/51.2/src/wayland/meta-wayland-color-management.c#L602-L610)
  uses the same range for encoding and target. A reported 10000 need not
  be the panel peak. [Client requests](https://github.com/GNOME/mutter/blob/51.2/src/wayland/meta-wayland-color-management.c#L1511-L1554)
  reject unsupported mastering and ignore content light levels. The separate
  [monitor metadata path](https://github.com/GNOME/mutter/blob/51.2/src/backends/meta-output.c#L541-L582)
  supplies chromaticities; a monitor-facing correction does not change what
  applications receive. Managed SDR can legitimately look less saturated
  than unmanaged wide-gamut output; that is distinct from the 50.5 fix.
* The [Night Light LUT](https://github.com/GNOME/mutter/blob/51.2/src/backends/meta-color-profile.c#L462-L482)
  includes channel multipliers. This alone does not establish their position
  relative to PQ on every device or prove the reported orange cast.

### Other claims from the supplied discussion (context only)

The comparison also covered GNOME Settings not restoring hidden SDR-native
mode, brightness persistence, screen sharing, cross-GPU scanout and the
reported Dell/Gigabyte/BenQ/LG desaturation cases. It contrasted KDE's
Night Light handling, HDR calibration and ICC controls, HLG and scRGB input,
SDR gamut expansion, screencasting and hardware offload. KWin's source does
show [HLG handling](https://github.com/KDE/kwin/blob/v6.8.0/src/wayland/colormanagement_v1.cpp#L363-L365)
and the DRM path above shows SDR gamut interpolation. The remaining desktop
UI, release-by-release, hardware and visual comparisons were not independently
verified here. They are not platform requirements or reasons to select a
compositor in code.

Rejected for this change: relative-BPC/relative intent selection, a permanent
full-range PQ description on mastering-capable systems, compositor detection,
EDID matching, manual playback peak override, invented brightness defaults,
per-scene output metadata, and new WCG SDR modes. The existing manual
headroom control is for HDR Lab only. Do not infer identical behavior across
compositors just because the protocol is portable.

## Qt presentation checks

* **Windows:** [DXGI monitor lookup](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qdxgihdrinfo.cpp)
  is fixed for native windows, not for unrelated adapter ownership. In
  [D3D11 creation](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhid3d11.cpp#L5439-L5520)
  capability is checked again; allocation failure can also retry with an
  SDR format. The [format getter](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhi.h#L1635-L1636)
  reports the request. A later view-creation failure is possible too. No
  reproduced successful-but-mismatched presentation; defer native inspection.
  No extra DXGI metadata, custom swapchain or new fallback policy.
* **macOS:** [QRhi Metal](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhimetal.mm#L6915-L6952)
  sets EDR state and color space for HDR, not SDR. [Cocoa](https://github.com/qt/qtbase/blob/v6.12.1/src/plugins/platforms/cocoa/qnsview_drawing.mm#L208-L254)
  can retag the existing content layer on backing changes. Reconcile only
  mismatched state before drawable acquisition, including profile-only changes.
  Preserve current vs potential headroom, ColorSync and the profile gamut
  hint. No evidence requiring a `toneMapMode` or CAEDRMetadata change.
* **Linux:** [6.10.2](https://github.com/qt/qtbase/blob/v6.10.2/src/gui/rhi/qrhivulkan.cpp#L8690-L8699),
  [6.10.3](https://github.com/qt/qtbase/blob/v6.10.3/src/gui/rhi/qrhivulkan.cpp#L8698-L8709)
  and [6.11.0](https://github.com/qt/qtbase/blob/v6.11.0/src/gui/rhi/qrhivulkan.cpp)
  accept both A2B10 and A2R10 HDR10 UNORM layouts. [6.11.1](https://github.com/qt/qtbase/blob/v6.11.1/src/gui/rhi/qrhivulkan.cpp),
  6.11.2–3, 6.12.0 and [6.12.1](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhivulkan.cpp#L9238-L9245)
  accept only A2B10. Both [older](https://github.com/qt/qtbase/blob/v6.10.2/src/gui/rhi/qrhivulkan.cpp#L8818-L8840)
  and [newer](https://github.com/qt/qtbase/blob/v6.12.1/src/gui/rhi/qrhivulkan.cpp#L9388-L9435)
  paths choose the first eligible HDR10 entry, then seek pass-through for
  that exact format. A later complete pair cannot protect another choice.
  The old A2B-only gate could both reject A2R-only systems and approve an
  unpaired first A2R choice on older Qt. No shader swizzle. The 6.10.2 floor
  includes the pass-through extension handling; remove the minor ceiling,
  not the matching-private-headers requirement. Recheck future QRhi changes.

The HDR gate does not prove which pair a subsequent SDR request gets.
For example, [Qt 6.10.2](https://github.com/qt/qtbase/blob/v6.10.2/src/gui/rhi/qrhivulkan.cpp#L8818-L8840)
can pick the first non-sRGB format without checking its color space for SDR.
With HDR A2R10 first, then HDR A2B10 and pass-through A2B10, rejecting HDR
does not prevent QRhi from reselecting the unpaired A2R10 for SDR. This is
a source-derived possibility, not an observed driver list. Record actual
WSI tuples and Wayland declaration ownership before expanding the gate.
