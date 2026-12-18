#import <QuartzCore/CAMetalLayer.h>

#include <memory>

#include <QWindow>
#include <QtTest>
#include <qpa/qplatformwindow_p.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

#include "platform/macos/MacMetalLayer.h"

class MacMetalLayerTest final : public QObject {
    Q_OBJECT
  private slots:
    void declarations_data();
    void declarations();
};

void MacMetalLayerTest::declarations_data() {
    QTest::addColumn<bool>("startInEdr");
    QTest::newRow("SDR") << false;
    QTest::newRow("EDR-to-SDR") << true;
}

void MacMetalLayerTest::declarations() {
    QFETCH(bool, startInEdr);
    QWindow window;
    window.setSurfaceType(QSurface::MetalSurface);
    window.resize(128, 128);
    window.create();
    auto* const cocoaWindow = window.nativeInterface<QNativeInterface::Private::QCocoaWindow>();
    QVERIFY(cocoaWindow);
    auto* const layer = static_cast<CAMetalLayer*>(cocoaWindow->contentLayer());
    QVERIFY([layer isKindOfClass:CAMetalLayer.class]);

    QRhiMetalInitParams params;
    std::unique_ptr<QRhi> rhi(QRhi::create(QRhi::Metal, &params));
    QVERIFY(rhi);
    for (bool const edr : {true, false}) {
        if (edr && !startInEdr) {
            continue;
        }
        std::unique_ptr<QRhiSwapChain> chain(rhi->newSwapChain());
        chain->setWindow(&window);
        auto const format = edr ? QRhiSwapChain::HDRExtendedSrgbLinear : QRhiSwapChain::SDR;
        if (edr && !chain->isFormatSupported(format)) {
            QSKIP("No EDR-capable screen for this Metal window");
        }
        chain->setFormat(format);
        std::unique_ptr<QRhiRenderPassDescriptor> pass(chain->newCompatibleRenderPassDescriptor());
        QVERIFY(pass);
        chain->setRenderPassDescriptor(pass.get());
        QVERIFY(chain->createOrResize());

        // Force both declarations to need repair on the same native layer.
        CGColorSpaceRef const inherited = CGColorSpaceCreateWithName(kCGColorSpaceDisplayP3);
        QVERIFY(inherited);
        layer.colorspace = inherited;
        CGColorSpaceRelease(inherited);
        layer.wantsExtendedDynamicRangeContent = !edr;
        reconcileMacMetalLayer(*chain);
        QVERIFY(layer.colorspace);
        CFStringRef const actual = CGColorSpaceGetName(layer.colorspace);
        QVERIFY(actual);
        QVERIFY(CFEqual(actual, edr ? kCGColorSpaceExtendedLinearSRGB : kCGColorSpaceSRGB));
        QCOMPARE(bool(layer.wantsExtendedDynamicRangeContent), edr);
        chain.reset();
    }
}

QTEST_MAIN(MacMetalLayerTest)
#include "tst_MacMetalLayer.moc"