#include "platform/linux/WaylandColorManagement.h"

#include <algorithm>
#include <cmath>

#include <QStringList>
#include <libplacebo/colorspace.h>

bool WaylandColorManagementCapabilities::supportsManagedSdr() const {
    return protocolAdvertised && protocolVersion >= requiredProtocolVersion && inventoryComplete &&
           parametricDescriptions && perceptualIntent && namedSrgbPrimaries && gamma22Transfer;
}

bool WaylandColorManagementCapabilities::supportsManagedDisplaySdr() const {
    return supportsManagedSdr() && explicitPrimaries && explicitLuminances;
}

bool WaylandColorManagementCapabilities::supportsManagedHdr10() const {
    return supportsManagedSdr() && namedBt2020Primaries && pqTransfer && explicitLuminances;
}

bool WaylandPreferredDescription::isCompleteAndValid() const {
    return parametric && primariesKnown && primaries.isValid() &&
           transferFunction != WaylandTransferFunction::Unknown && luminancesKnown &&
           std::isfinite(minimumLuminanceNits) && minimumLuminanceNits >= 0.0f && std::isfinite(maximumLuminanceNits) &&
           maximumLuminanceNits > minimumLuminanceNits && std::isfinite(referenceWhiteNits) &&
           referenceWhiteNits > minimumLuminanceNits && targetLuminanceKnown &&
           std::isfinite(targetMinimumLuminanceNits) && targetMinimumLuminanceNits >= 0.0f &&
           targetMinimumLuminanceNits < referenceWhiteNits && std::isfinite(targetMaximumLuminanceNits) &&
           targetMaximumLuminanceNits > targetMinimumLuminanceNits &&
           (!targetPrimariesKnown || targetPrimaries.isValid());
}

std::optional<DisplayState> displayStateFromWaylandDescription(WaylandPreferredDescription const& description) {
    if (!description.isCompleteAndValid()) {
        return std::nullopt;
    }

    float const headroom = std::max(1.0f, description.targetMaximumLuminanceNits / description.referenceWhiteNits);
    DisplayState state;
    state.valid = true;
    state.colorMode = headroom > 1.0f ? DisplayColorMode::HighDynamicRange : DisplayColorMode::StandardDynamicRange;
    state.luminanceBehavior = DisplayLuminanceBehavior::DisplayReferred;
    state.targetPrimariesKnown = true;
    state.targetPrimaries = description.targetPrimariesKnown ? description.targetPrimaries : description.primaries;
    if (headroom == 1.0f) {
        auto const& p = state.targetPrimaries;
        pl_raw_primaries const native{
            {p.red.x, p.red.y}, {p.green.x, p.green.y}, {p.blue.x, p.blue.y}, {p.white.x, p.white.y}};
        if (!pl_primaries_superset(pl_raw_primaries_get(PL_COLOR_PRIM_BT_709), &native)) {
            state.colorMode = DisplayColorMode::WideColorGamut;
        }
    }
    state.sdrWhiteKnown = true;
    state.luminanceKnown = true;
    state.sdrWhiteNits = description.referenceWhiteNits;
    state.minLuminanceNits = description.targetMinimumLuminanceNits;
    state.maxLuminanceNits = description.targetMaximumLuminanceNits;
    state.currentHeadroom = headroom;
    state.potentialHeadroom = headroom;
    return state;
}

WaylandSurfaceSelection selectWaylandSurface(WaylandColorManagementCapabilities const& capabilities) {
    if (capabilities.supportsManagedSdr()) {
        bool const managedHdr10 = capabilities.supportsManagedHdr10();
        return {
            .mode = WaylandSdrSurfaceMode::ManagedGamma22,
            .diagnostic =
                managedHdr10 ? QStringLiteral("SunPlayer-owned color-management-v1 · display-adaptive SDR / BT.2020 PQ")
                : capabilities.supportsManagedDisplaySdr()
                    ? QStringLiteral("SunPlayer-owned color-management-v1 v2 · display primaries · gamma 2.2 SDR")
                    : QStringLiteral("SunPlayer-owned color-management-v1 · sRGB primaries · gamma 2.2"),
        };
    }

    QStringList missing;
    if (!capabilities.protocolAdvertised) {
        missing.append(QStringLiteral("color-management-v1 unavailable"));
    } else if (capabilities.protocolVersion < WaylandColorManagementCapabilities::requiredProtocolVersion) {
        missing.append(QStringLiteral("color-management-v1 version 2"));
    } else if (!capabilities.inventoryComplete) {
        missing.append(QStringLiteral("capability inventory incomplete"));
    } else {
        if (!capabilities.parametricDescriptions) {
            missing.append(QStringLiteral("parametric descriptions"));
        }
        if (!capabilities.perceptualIntent) {
            missing.append(QStringLiteral("perceptual intent"));
        }
        if (!capabilities.namedSrgbPrimaries) {
            missing.append(QStringLiteral("named sRGB primaries"));
        }
        if (!capabilities.gamma22Transfer) {
            missing.append(QStringLiteral("gamma22 transfer"));
        }
    }

    return {
        .mode = WaylandSdrSurfaceMode::UnmanagedSrgb,
        .diagnostic = QStringLiteral("Unmanaged assumed-sRGB SDR · missing %1").arg(missing.join(QStringLiteral(", "))),
    };
}

WaylandPresentationMode selectWaylandPresentationMode(WaylandSdrSurfaceMode startupMode,
                                                      WaylandColorManagementCapabilities const& capabilities,
                                                      DisplayState const& display,
                                                      std::uint64_t graphicsDeviceGeneration,
                                                      WaylandSurfaceRejection const& rejection) {
    if (startupMode == WaylandSdrSurfaceMode::UnmanagedSrgb) {
        return WaylandPresentationMode::UnmanagedSrgb;
    }
    bool const rejected = rejection.graphicsDeviceGeneration == graphicsDeviceGeneration;
    if (display.valid && display.colorMode == DisplayColorMode::HighDynamicRange &&
        capabilities.supportsManagedHdr10() && !(rejected && rejection.hdr10)) {
        return WaylandPresentationMode::ManagedHdr10Pq;
    }
    if (display.valid && display.targetPrimariesKnown && capabilities.supportsManagedDisplaySdr() &&
        !(rejected && rejection.displaySdr)) {
        return WaylandPresentationMode::ManagedDisplaySdr;
    }
    return WaylandPresentationMode::ManagedGamma22Sdr;
}
