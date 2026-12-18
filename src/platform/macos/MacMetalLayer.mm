#include "platform/macos/MacMetalLayer.h"

#import <QuartzCore/CAMetalLayer.h>

#include <QThread>
#include <QWindow>
#include <qpa/qplatformwindow_p.h>
#include <rhi/qrhi.h>

void reconcileMacMetalLayer(QRhiSwapChain const& swapChain) {
    Q_ASSERT(QThread::isMainThread());
    Q_ASSERT(swapChain.format() == QRhiSwapChain::SDR || swapChain.format() == QRhiSwapChain::HDRExtendedSrgbLinear);
    auto* const cocoaWindow = swapChain.window()->nativeInterface<QNativeInterface::Private::QCocoaWindow>();
    Q_ASSERT(cocoaWindow);
    auto* const layer = static_cast<CAMetalLayer*>(cocoaWindow->contentLayer());
    Q_ASSERT([layer isKindOfClass:CAMetalLayer.class]);

    // Qt 6.12.1 only sets these properties for HDR. Cocoa can also replace
    // the layer color space on a backing change without a swapchain resize.
    bool const edr = swapChain.format() == QRhiSwapChain::HDRExtendedSrgbLinear;
    CFStringRef const expected = edr ? kCGColorSpaceExtendedLinearSRGB : kCGColorSpaceSRGB;
    CFStringRef const current = layer.colorspace ? CGColorSpaceGetName(layer.colorspace) : nullptr;
    if (!current || !CFEqual(current, expected)) {
        CGColorSpaceRef const space = CGColorSpaceCreateWithName(expected);
        if (!space) {
            qFatal("Could not create the Metal presentation color space");
        }
        layer.colorspace = space;
        CGColorSpaceRelease(space);
    }
    if (layer.wantsExtendedDynamicRangeContent != edr) {
        layer.wantsExtendedDynamicRangeContent = edr;
    }
}