#include <QSignalSpy>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QPoint>
#include <QRegularExpression>
#include <QtCore/qfloat16.h>
#include <QtTest>

#ifdef Q_OS_LINUX
#include "platform/DisplayStateProvider.h"
#include "platform/linux/LinuxWaylandWindowContext.h"
#include <QGuiApplication>
#include <QWindow>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/codec_par.h>
#include <libavcodec/packet.h>
#include <libavutil/dovi_meta.h>
#include <libavutil/frame.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/mastering_display_metadata.h>
#include <libplacebo/colorspace.h>
#include <libplacebo/config.h>
#include <libplacebo/renderer.h>
#include <libplacebo/tone_mapping.h>
}

#include <rhi/qrhi.h>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

#include "graphics/GraphicsBackendFactory.h"
#include "graphics/GraphicsDeviceDomain.h"
#include "media/DecodedVideoFrame.h"
#include "media/FfmpegFirstFrameDecoder.h"
#include "media/FfmpegHardwareDevice.h"
#include "media/ffmpeg/FfmpegVideoDecodeFallback.h"
#include "media/ffmpeg/FfmpegVideoPacketDecoder.h"
#include "playback/VideoFrameQueue.h"
#include "presentation/HdrCompositor.h"
#include "presentation/PresentationSurfaceContract.h"
#include "video/DecodedVideoSource.h"
#include "video/LibplaceboDecodedVideoProducer.h"
#include "video/VideoTargetInterop.h"

namespace {
struct FloatPixel {
    float red = 0.0f;
    float green = 0.0f;
    float blue = 0.0f;
    float alpha = 0.0f;
};

enum class HdrFixtureKind {
    StaticPq,
    Hlg,
    Hdr10Plus,
    DolbyVision,
};

FloatPixel pixel(QRhiReadbackResult const& readback, int x, int y) {
    Q_ASSERT(readback.format == QRhiTexture::RGBA16F);
    Q_ASSERT(x >= 0 && x < readback.pixelSize.width());
    Q_ASSERT(y >= 0 && y < readback.pixelSize.height());
    Q_ASSERT(readback.data.size() >=
             readback.pixelSize.width() * readback.pixelSize.height() * 4 * qsizetype(sizeof(qfloat16)));
    qsizetype const offset = (static_cast<qsizetype>(y) * readback.pixelSize.width() + x) * 4 * sizeof(qfloat16);
    std::array<qfloat16, 4> values;
    std::memcpy(values.data(), readback.data.constData() + offset, sizeof(values));
    return {
        static_cast<float>(values[0]),
        static_cast<float>(values[1]),
        static_cast<float>(values[2]),
        static_cast<float>(values[3]),
    };
}

QByteArray expectedFixtureHash(QString const& manifestPath) {
    QFile manifest(manifestPath);
    if (!manifest.open(QIODevice::ReadOnly)) {
        return {};
    }
    QString const contents = QString::fromUtf8(manifest.readAll());
    QRegularExpressionMatch const match = QRegularExpression(QStringLiteral("^sha256\\s*=\\s*\"([0-9a-f]{64})\"\\s*$"),
                                                             QRegularExpression::MultilineOption)
                                              .match(contents);
    return match.hasMatch() ? match.captured(1).toLatin1() : QByteArray();
}

QByteArray fixtureHash(QString const& fixturePath) {
    QFile fixture(fixturePath);
    if (!fixture.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QCryptographicHash::hash(fixture.readAll(), QCryptographicHash::Sha256).toHex();
}

void compareNear(float actual, float expected, float tolerance) {
    QVERIFY2(std::abs(actual - expected) <= tolerance,
             qPrintable(QStringLiteral("Expected %1 ± %2, got %3").arg(expected).arg(tolerance).arg(actual)));
}

void compareBorder(QRhiReadbackResult const& actual, QRhiReadbackResult const& expected, float tolerance,
                   int borderWidth = 4) {
    QCOMPARE(actual.format, QRhiTexture::RGBA16F);
    QCOMPARE(expected.format, actual.format);
    QCOMPARE(actual.pixelSize, expected.pixelSize);
    int const width = actual.pixelSize.width();
    int const height = actual.pixelSize.height();
    QVERIFY(width >= borderWidth * 2);
    QVERIFY(height >= borderWidth * 2);

    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (x >= borderWidth && x < width - borderWidth && y >= borderWidth && y < height - borderWidth) {
                continue;
            }
            FloatPixel const actualPixel = pixel(actual, x, y);
            FloatPixel const expectedPixel = pixel(expected, x, y);
            std::array const channels{actualPixel.red, actualPixel.green, actualPixel.blue};
            std::array const expectedChannels{expectedPixel.red, expectedPixel.green, expectedPixel.blue};
            for (std::size_t channel = 0; channel < channels.size(); ++channel) {
                QVERIFY2(std::abs(channels[channel] - expectedChannels[channel]) <= tolerance,
                         qPrintable(QStringLiteral("Border mismatch at (%1, %2), channel %3: expected %4 ± %5, got %6")
                                        .arg(x)
                                        .arg(y)
                                        .arg(static_cast<int>(channel))
                                        .arg(expectedChannels[channel])
                                        .arg(tolerance)
                                        .arg(channels[channel])));
            }
            QVERIFY2(
                std::abs(actualPixel.alpha - 1.0f) <= 0.002f,
                qPrintable(
                    QStringLiteral("Border alpha mismatch at (%1, %2): got %3").arg(x).arg(y).arg(actualPixel.alpha)));
        }
    }
}

RenderedVideoSurfaceState surfaceState(GraphicsDeviceDomain& graphics, std::uint64_t contentRevision,
                                       float referenceWhiteNits = 203.0f, QSize pixelSize = {4, 4},
                                       float targetPeakHeadroom = 1.0f,
                                       std::optional<ColorPrimaries> targetPrimaries = std::nullopt,
                                       float targetMinimumLuminanceNits = 0.0f,
                                       bool targetMinimumLuminanceKnown = true) {
    RenderedVideoSurfaceState state{
        .description =
            {
                .pixelSize = pixelSize,
                .color =
                    {
                        .referenceWhiteNits = referenceWhiteNits,
                        .targetMinimumLuminanceKnown = targetMinimumLuminanceKnown,
                        .targetMinimumLuminanceNits = targetMinimumLuminanceNits,
                        .targetPeakHeadroom = targetPeakHeadroom,
                        .hdrPresentationActive = targetPeakHeadroom > 1.0f,
                    },
            },
        .graphicsDeviceGeneration = graphics.generation(),
        .contentRevision = contentRevision,
    };
    if (targetPrimaries) {
        state.description.color.targetPrimariesKnown = true;
        state.description.color.targetPrimaries = *targetPrimaries;
    }
    return state;
}

std::shared_ptr<DecodedVideoFrame const> withoutSideData(DecodedVideoFrame const& source, AVFrameSideDataType type,
                                                         QString& error) {
    auto const freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(freeFrame)> copy(av_frame_clone(&source.ffmpegFrame()), freeFrame);
    if (!copy) {
        error = QStringLiteral("Could not clone PQ fixture");
        return {};
    }
    av_frame_remove_side_data(copy.get(), type);
    auto identity = source.identity();
    ++identity.decoderRevision;
    return DecodedVideoFrame::clone(*copy, identity, source.timing().timeBase, std::nullopt, std::nullopt, &error);
}

struct DecodedFrameCapture {
    QString error;
    QRhiReadbackResult readback;
    QRhiReadbackResult compositionReadback;
    VideoFrameImportDiagnostics input;
    RenderedVideoProducerDiagnostics producer;

    bool isSuccess() const {
        return error.isEmpty() && input.isValid() && producer.isValid() && !readback.data.isEmpty();
    }
};

DecodedFrameCapture captureDecodedFrame(GraphicsDeviceDomain& graphics, std::shared_ptr<DecodedVideoFrame const> frame,
                                        float referenceWhiteNits = 203.0f, float targetPeakHeadroom = 1.0f,
                                        std::optional<ColorPrimaries> targetPrimaries = std::nullopt,
                                        float targetMinimumLuminanceNits = 0.0f,
                                        std::optional<float> compositionSdrScale = std::nullopt,
                                        QSize targetPixelSize = {}, bool targetMinimumLuminanceKnown = true,
                                        bool preferHdr10Plus = false,
                                        std::optional<int> sourceHdrReferenceWhiteNits = std::nullopt,
                                        bool absolutePqEnabled = false, bool absolutePqAvailable = false) {
    DecodedFrameCapture result;
    GraphicsDeviceExecutionScope execution = graphics.acquireExecutionScope();
    QRhi& rhi = graphics.rhi();
    DecodedVideoSource source(std::move(frame), VideoTargetReadback::Enabled);
    source.setToneMappingSettings({.peakDetectionEnabled = false});
    source.setPreferHdr10Plus(preferHdr10Plus);
    source.setAbsolutePqEnabled(absolutePqEnabled);
    LibplaceboDecodedVideoProducer producer(graphics, source, VideoTargetReadback::Enabled);
    if (!targetPixelSize.isValid()) {
        targetPixelSize = source.currentFrame()->geometry().visibleSize;
    }
    RenderedVideoSurfaceState state =
        surfaceState(graphics, source.contentRevision(), referenceWhiteNits, targetPixelSize, targetPeakHeadroom,
                     targetPrimaries, targetMinimumLuminanceNits, targetMinimumLuminanceKnown);
    state.description.color.absolutePqAvailable = absolutePqAvailable;
    // Keep the established endpoint oracles explicit. The adjustable-reference
    // test below exercises the new default and both presets on retained frames.
    source.setSourceHdrReferenceWhiteNits(sourceHdrReferenceWhiteNits.value_or(203));
    state.contentRevision = source.contentRevision();
    if (producer.ensureSurface(state) != VideoOperationResult::Ready) {
        result.error = producer.diagnostics().target.fallbackReason;
        return result;
    }

    std::unique_ptr<QRhiTexture> uiTexture;
    std::unique_ptr<QRhiTexture> subtitleTexture;
    std::unique_ptr<QRhiTexture> compositionTexture;
    std::unique_ptr<QRhiTextureRenderTarget> compositionTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> compositionPass;
    std::unique_ptr<HdrCompositor> compositor;
    if (compositionSdrScale) {
        uiTexture.reset(rhi.newTexture(QRhiTexture::RGBA8, {1, 1}, 1));
        subtitleTexture.reset(rhi.newTexture(QRhiTexture::RGBA8, {1, 1}, 1));
        compositionTexture.reset(rhi.newTexture(QRhiTexture::RGBA16F, state.description.pixelSize, 1,
                                                QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        if (!uiTexture->create() || !subtitleTexture->create() || !compositionTexture->create()) {
            result.error = QStringLiteral("Could not create composition capture textures");
            return result;
        }
        QRhiTextureRenderTargetDescription const description(QRhiColorAttachment(compositionTexture.get()));
        compositionTarget.reset(rhi.newTextureRenderTarget(description));
        compositionPass.reset(compositionTarget->newCompatibleRenderPassDescriptor());
        compositionTarget->setRenderPassDescriptor(compositionPass.get());
        if (!compositionTarget->create()) {
            result.error = QStringLiteral("Could not create composition capture target");
            return result;
        }
        compositor = std::make_unique<HdrCompositor>(rhi);
        if (compositor->initialize(*compositionPass, &producer.textureForComposition(), subtitleTexture.get(),
                                   *uiTexture) != HdrCompositor::ResourceResult::Ready) {
            result.error = QStringLiteral("Could not initialize composition capture");
            return result;
        }
    }

    QRhiCommandBuffer* commandBuffer = nullptr;
    if (rhi.beginOffscreenFrame(&commandBuffer) != QRhi::FrameOpSuccess || !commandBuffer) {
        result.error = QStringLiteral("Could not begin offscreen frame");
        return result;
    }

    auto const abortFrame = [&] {
        rhi.endOffscreenFrame(QRhi::SkipPresent);
        producer.submissionAborted();
        producer.discardPendingRender();
    };
    if (producer.render(*commandBuffer, state) != VideoOperationResult::Ready ||
        producer.prepareForComposition(*commandBuffer) != VideoOperationResult::Ready) {
        result.error = producer.diagnostics().target.fallbackReason;
        abortFrame();
        result.input = producer.frameImportDiagnostics();
        result.producer = producer.diagnostics();
        return result;
    }

    if (compositionSdrScale) {
        QByteArray const transparentPixel(4, '\0');
        QRhiResourceUpdateBatch* uploads = rhi.nextResourceUpdateBatch();
        uploads->uploadTexture(uiTexture.get(), QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                                    0, 0, QRhiTextureSubresourceUploadDescription(transparentPixel))));
        uploads->uploadTexture(subtitleTexture.get(),
                               QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                   0, 0, QRhiTextureSubresourceUploadDescription(transparentPixel))));
        commandBuffer->resourceUpdate(uploads);

        HdrCompositorParameters parameters;
        parameters.viewportSize = {static_cast<float>(state.description.pixelSize.width()),
                                   static_cast<float>(state.description.pixelSize.height())};
        parameters.videoOrigin = {0.0f, 0.0f};
        parameters.videoSize = parameters.viewportSize;
        parameters.sdrScale = *compositionSdrScale;
        parameters.ndcYUp = rhi.isYUpInNDC() ? 1.0f : 0.0f;
        parameters.outputEncoding = 2.0f;
        compositor->render(*commandBuffer, *compositionTarget, state.description.pixelSize, parameters);
    }

    bool readbackCompleted = false;
    bool compositionReadbackCompleted = !compositionSdrScale.has_value();
    result.readback.completed = [&readbackCompleted] { readbackCompleted = true; };
    result.compositionReadback.completed = [&compositionReadbackCompleted] { compositionReadbackCompleted = true; };
    QRhiResourceUpdateBatch* updates = rhi.nextResourceUpdateBatch();
    updates->readBackTexture(QRhiReadbackDescription(&producer.textureForComposition()), &result.readback);
    if (compositionSdrScale) {
        updates->readBackTexture(QRhiReadbackDescription(compositionTexture.get()), &result.compositionReadback);
    }
    commandBuffer->resourceUpdate(updates);

    QRhi::FrameOpResult const frameResult = rhi.endOffscreenFrame();
    if (frameResult == QRhi::FrameOpSuccess) {
        producer.submissionAccepted();
        producer.commitPendingRender();
    } else {
        producer.submissionAborted();
        producer.discardPendingRender();
        result.error = QStringLiteral("Could not finish offscreen frame");
        return result;
    }
    if (!readbackCompleted || !compositionReadbackCompleted) {
        result.error = QStringLiteral("Decoded-frame capture readback did not complete");
        return result;
    }
    result.input = producer.frameImportDiagnostics();
    result.producer = producer.diagnostics();
    return result;
}

DecodedFrameCapture captureDecodedFrameAtSize(GraphicsDeviceDomain& graphics,
                                              std::shared_ptr<DecodedVideoFrame const> frame, QSize targetPixelSize) {
    return captureDecodedFrame(graphics, std::move(frame), 203.0f, 1.0f, std::nullopt, 0.0f, std::nullopt,
                               targetPixelSize);
}

std::array<FloatPixel, 4> neutralPatchPixels(QRhiReadbackResult const& readback) {
    return {
        pixel(readback, 32, 72),
        pixel(readback, 96, 72),
        pixel(readback, 160, 72),
        pixel(readback, 224, 72),
    };
}

void verifyNeutralPatchProperties(std::array<FloatPixel, 4> const& patches, float targetPeakHeadroom,
                                  float neutralChannelTolerance = 0.025f) {
    float previous = -1.0f;
    for (FloatPixel const& patch : patches) {
        QVERIFY(std::isfinite(patch.red));
        QVERIFY(std::isfinite(patch.green));
        QVERIFY(std::isfinite(patch.blue));
        QVERIFY(std::isfinite(patch.alpha));
        compareNear(patch.red, patch.green, neutralChannelTolerance);
        compareNear(patch.green, patch.blue, neutralChannelTolerance);
        compareNear(patch.alpha, 1.0f, 0.002f);
        QVERIFY2(
            patch.red > previous,
            qPrintable(QStringLiteral("Neutral patches are not increasing: %1 after %2").arg(patch.red).arg(previous)));
        QVERIFY2(
            patch.red <= targetPeakHeadroom * 1.005f,
            qPrintable(QStringLiteral("Patch %1 exceeds target headroom %2").arg(patch.red).arg(targetPeakHeadroom)));
        previous = patch.red;
    }
}

bool captureProducer(QRhi& rhi, LibplaceboDecodedVideoProducer& producer, RenderedVideoSurfaceState const& state,
                     QRhiReadbackResult& readback) {
    if (producer.ensureSurface(state) != VideoOperationResult::Ready) {
        return false;
    }
    QRhiCommandBuffer* commands = nullptr;
    if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess || !commands) {
        return false;
    }
    if (producer.render(*commands, state) != VideoOperationResult::Ready ||
        producer.prepareForComposition(*commands) != VideoOperationResult::Ready) {
        rhi.endOffscreenFrame(QRhi::SkipPresent);
        producer.submissionAborted();
        producer.discardPendingRender();
        return false;
    }
    bool completed = false;
    readback.completed = [&] { completed = true; };
    auto* updates = rhi.nextResourceUpdateBatch();
    updates->readBackTexture(QRhiReadbackDescription(&producer.textureForComposition()), &readback);
    commands->resourceUpdate(updates);
    if (rhi.endOffscreenFrame() != QRhi::FrameOpSuccess) {
        producer.submissionAborted();
        producer.discardPendingRender();
        return false;
    }
    producer.submissionAccepted();
    producer.commitPendingRender();
    return completed;
}

} // namespace

class FfmpegFirstFrameTest final : public QObject {
    Q_OBJECT

  public:
    static void initMain() {
#ifdef Q_OS_WIN
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#elif defined(Q_OS_LINUX)
        prepareLinuxWaylandPlatform();
#endif
    }

  private:
    std::unique_ptr<GraphicsDeviceDomain> createDeviceDomain() {
#ifdef Q_OS_LINUX
        return GraphicsBackendFactory::createDeviceDomain(m_window);
#else
        return GraphicsBackendFactory::createDeviceDomain();
#endif
    }
#ifdef Q_OS_LINUX
    std::unique_ptr<LinuxWaylandWindowContext> m_windowContext;
    QWindow m_window;
#endif

  private slots:
    void initTestCase() {
#ifdef Q_OS_LINUX
        m_windowContext = std::make_unique<LinuxWaylandWindowContext>(*qGuiApp);
        m_window.setSurfaceType(QSurface::VulkanSurface);
        m_windowContext->configureWindow(m_window);
#endif
    }
    void cleanupTestCase() {
#ifdef Q_OS_LINUX
        m_windowContext->releaseWindow(m_window);
        m_windowContext.reset();
#endif
    }
    void nativeColorDeclarationTransitions();
    void continuousVaapiDecodeAndImport();
    void finalColorEncoding_data();
    void finalColorEncoding();
    void wcgSdrRetainedFrameTargetChanges();
    void retainsStreamHdr10PlusAtTheDecodeBoundary();
    void hdrInputAcceptance_data();
    void hdrInputAcceptance();
    void hdrReferenceWhiteRerendersRetainedFrame_data();
    void hdrReferenceWhiteRerendersRetainedFrame();
    void toneMappingSettingsRerenderRetainedFrame();
    void absolutePqPhysicalOutput_data();
    void absolutePqPhysicalOutput();
    void nominalSdrTargetPreservesWcg();
    void unknownSdrBlackPreservesPqNearBlack();
    void dualFormatPreferenceRemapsPausedFrame_data();
    void dualFormatPreferenceRemapsPausedFrame();
    void realDemuxDecodeImportAndComposition();
    void compressedYuvMetadataAndRendering();
    void continuousDecodeDrainsEveryFrame();
    void seekDecodesInterFramePreroll();
    void longTimelineSeekUses64BitTarget();
    void hardwareDecodeFailureRetriesSoftware();
    void nativeHardwareDecodeDirectImport_data();
    void nativeHardwareDecodeDirectImport();
    void continuousVideoToolboxDecodeAndImport();
    void metalTargetResizesBeforeFirstSubmission();
    void continuousD3d11DecodeRetainsBoundedFrames();
    void d3d11HardwareDecodeSafeImport();
    void d3d11P010HardwareDecodeSafeImport();
};

void FfmpegFirstFrameTest::nativeColorDeclarationTransitions() {
#ifndef Q_OS_LINUX
    QSKIP("The explicit native declaration controller is Wayland-specific");
#else
    auto provider = m_windowContext->takeDisplayStateProvider(nullptr);
    QSignalSpy feedback(provider.get(), &DisplayStateProvider::stateChanged);
    provider->attach(m_window);
    auto detach = qScopeGuard([&] { provider->detach(); });
    // Supersede pending feedback, or stay unmanaged across native surface recreation.
    m_window.destroy();
    m_window.create();
    QVERIFY(m_window.handle());
    provider->refresh();
    QTRY_VERIFY_WITH_TIMEOUT(!feedback.isEmpty(), 5000);
    bool const requireManaged = qEnvironmentVariableIsSet("SUNPLAYER_REQUIRE_MANAGED_WAYLAND");
    DisplayState display;
    display.valid = true;
    display.colorMode = DisplayColorMode::HighDynamicRange;
    display.targetPrimariesKnown = true;
    display.targetPrimaries = {{.68f, .32f}, {.265f, .69f}, {.15f, .06f}, {.3127f, .329f}};
    auto contract = m_windowContext->desiredContract(display, 100);
    if (contract.encoding == PresentationOutputEncoding::Srgb) {
        QVERIFY2(!requireManaged, "Managed color is unavailable");
        QVERIFY(!feedback.last().first().value<DisplayState>().valid);
        return;
    }
    if (requireManaged) {
        QVERIFY(feedback.last().first().value<DisplayState>().valid);
    }
    if (!contract.hdr10Required()) {
        QVERIFY2(!requireManaged, "Managed PQ is unavailable");
        QSKIP("The test compositor does not support the managed PQ contract");
    }
    display.colorMode = DisplayColorMode::WideColorGamut;
    if (m_windowContext->desiredContract(display, 100).sdrPrimaries != display.targetPrimaries) {
        QVERIFY2(!requireManaged, "Managed display-primary SDR is unavailable");
        QSKIP("This combined lifecycle scenario requires explicit SDR primaries");
    }
    display.colorMode = DisplayColorMode::HighDynamicRange;
    contract = m_windowContext->desiredContract(display, 100);
    auto* const handle = m_window.handle();
    auto const finish = [&](float headroom = 4.0f) {
        PresentationSurfaceController::Preparation result;
        auto const peak = contract.pqCompositionPeakNits(headroom);
        QTRY_VERIFY_WITH_TIMEOUT((result = m_windowContext->prepareFrame(m_window, contract, peak)) !=
                                     PresentationSurfaceController::Preparation::Pending,
                                 5000);
        QCOMPARE(result, PresentationSurfaceController::Preparation::Ready);
        m_windowContext->applyPrepared(m_window);
        QCOMPARE(m_window.handle(), handle);
        QVERIFY(!m_window.isVisible());
    };
    // Supersede an asynchronous PQ request with SDR, then return to PQ.
    QCOMPARE(m_windowContext->prepareFrame(m_window, contract, contract.pqCompositionPeakNits(4.0f)),
             PresentationSurfaceController::Preparation::Pending);
    display.colorMode = DisplayColorMode::WideColorGamut;
    contract = m_windowContext->desiredContract(display, 100);
    QCOMPARE(contract.encoding, PresentationOutputEncoding::Gamma22);
    QCOMPARE(contract.sdrPrimaries, display.targetPrimaries);
    finish();
    display.colorMode = DisplayColorMode::HighDynamicRange;
    contract = m_windowContext->desiredContract(display, 100);
    QVERIFY(contract.hdr10Required());
    finish();
    // Neither a quantized white point nor sub-nit drift changes the PQ declaration.
    display.targetPrimaries.white = {320.0f / 1024.0f, 337.0f / 1024.0f};
    contract = m_windowContext->desiredContract(display, 100);
    QCOMPARE(m_windowContext->prepareFrame(m_window, contract, contract.pqCompositionPeakNits(4.001f)),
             PresentationSurfaceController::Preparation::Ready);
    m_windowContext->applyPrepared(m_window);
    finish(2.0f);
    display.colorMode = DisplayColorMode::StandardDynamicRange;
    display.targetPrimaries = srgbColorPrimaries;
    contract = m_windowContext->desiredContract(display, 100);
    finish();
    // Explicit-primary sRGB and canonical sRGB have equal shared contracts.
    // Rejection must clear the failed request even without a contract change.
    m_windowContext->rejectTarget(100, contract, "test explicit SDR rejection");
    auto const rejected = contract;
    contract = m_windowContext->desiredContract(display, 100);
    QCOMPARE(contract, rejected);
    finish();
    display.colorMode = DisplayColorMode::HighDynamicRange;
    contract = m_windowContext->desiredContract(display, 100);
    QVERIFY(contract.hdr10Required());
    finish();
    m_windowContext->rejectTarget(100, contract, "test PQ rejection");
    contract = m_windowContext->desiredContract(display, 100);
    QCOMPARE(contract.encoding, PresentationOutputEncoding::Gamma22);
    finish();
    contract = m_windowContext->desiredContract(display, 101);
    QVERIFY(contract.hdr10Required());
    finish();
    // A separate failed PQ attempt still permits explicit WCG SDR.
    m_windowContext->rejectTarget(101, contract, "test independent PQ rejection");
    display.colorMode = DisplayColorMode::WideColorGamut;
    display.targetPrimaries = {{.68f, .32f}, {.265f, .69f}, {.15f, .06f}, {.3127f, .329f}};
    contract = m_windowContext->desiredContract(display, 101);
    QCOMPARE(contract.sdrPrimaries, display.targetPrimaries);
    finish();
#endif
}

void FfmpegFirstFrameTest::retainsStreamHdr10PlusAtTheDecodeBoundary() {
    AVCodec const* decoder = avcodec_find_decoder(AV_CODEC_ID_RAWVIDEO);
    QVERIFY(decoder);

    auto const freeParameters = [](AVCodecParameters* parameters) { avcodec_parameters_free(&parameters); };
    std::unique_ptr<AVCodecParameters, decltype(freeParameters)> parameters(avcodec_parameters_alloc(), freeParameters);
    QVERIFY(parameters);
    parameters->codec_type = AVMEDIA_TYPE_VIDEO;
    parameters->codec_id = AV_CODEC_ID_RAWVIDEO;
    parameters->format = AV_PIX_FMT_RGB24;
    parameters->width = 2;
    parameters->height = 2;
    parameters->color_primaries = AVCOL_PRI_BT2020;
    parameters->color_trc = AVCOL_TRC_SMPTE2084;
    parameters->color_space = AVCOL_SPC_RGB;
    parameters->color_range = AVCOL_RANGE_JPEG;

    AVPacketSideData* streamMetadata =
        av_packet_side_data_new(&parameters->coded_side_data, &parameters->nb_coded_side_data,
                                AV_PKT_DATA_DYNAMIC_HDR10_PLUS, sizeof(AVDynamicHDRPlus), 0);
    QVERIFY(streamMetadata);
    std::memset(streamMetadata->data, 0, streamMetadata->size);
    auto* hdr10Plus = reinterpret_cast<AVDynamicHDRPlus*>(streamMetadata->data);
    hdr10Plus->itu_t_t35_country_code = 0xb5;
    hdr10Plus->application_version = 0;
    hdr10Plus->num_windows = 1;
    hdr10Plus->params[0].maxscl[0] = {1, 1};
    hdr10Plus->params[0].maxscl[1] = {4, 5};
    hdr10Plus->params[0].maxscl[2] = {3, 5};
    hdr10Plus->params[0].average_maxrgb = {1, 2};

    AVPacketSideData* dolbyVisionConfiguration =
        av_packet_side_data_new(&parameters->coded_side_data, &parameters->nb_coded_side_data, AV_PKT_DATA_DOVI_CONF,
                                sizeof(AVDOVIDecoderConfigurationRecord), 0);
    QVERIFY(dolbyVisionConfiguration);
    std::memset(dolbyVisionConfiguration->data, 0, dolbyVisionConfiguration->size);
    auto* dovi = reinterpret_cast<AVDOVIDecoderConfigurationRecord*>(dolbyVisionConfiguration->data);
    dovi->dv_version_major = 1;
    dovi->dv_profile = 8;
    dovi->rpu_present_flag = 1;
    dovi->bl_present_flag = 1;
    dovi->dv_bl_signal_compatibility_id = 1;

    std::array<FfmpegAvPacketPtr, 2> packets;
    for (std::size_t index = 0; index < packets.size(); ++index) {
        AVPacket* rawPacket = av_packet_alloc();
        QVERIFY(rawPacket);
        QVERIFY(av_new_packet(rawPacket, 2 * 2 * 3) >= 0);
        std::memset(rawPacket->data, 0x80, rawPacket->size);
        rawPacket->pts = static_cast<std::int64_t>(index);
        rawPacket->duration = 1;
        packets[index].reset(rawPacket);
    }

    auto* packetMetadata = reinterpret_cast<AVDynamicHDRPlus*>(
        av_packet_new_side_data(packets[0].get(), AV_PKT_DATA_DYNAMIC_HDR10_PLUS, sizeof(AVDynamicHDRPlus)));
    QVERIFY(packetMetadata);
    std::memset(packetMetadata, 0, sizeof(*packetMetadata));
    packetMetadata->itu_t_t35_country_code = 0xb5;
    packetMetadata->application_version = 0;
    packetMetadata->num_windows = 1;
    packetMetadata->params[0].maxscl[0] = {1, 1};
    packetMetadata->params[0].maxscl[1] = {4, 5};
    packetMetadata->params[0].maxscl[2] = {3, 5};
    packetMetadata->params[0].average_maxrgb = {3, 4};

    std::size_t nextPacket = 0;
    std::vector<std::shared_ptr<DecodedVideoFrame const>> decodedFrames;
    bool hardwareSelected = false;

    FfmpegVideoDecodeResult const result = decodeFfmpegVideoPackets(
        {
            .input = QStringLiteral("memory:hdr10plus"),
            .firstFrameIdentity =
                {
                    .playbackGeneration = 31,
                    .decoderRevision = 1,
                    .frameId = 1,
                },
        },
        *decoder, *parameters, {1, 24}, {1, 1},
        {
            .containerFormat = QStringLiteral("rawvideo-test"),
            .decoderName = QString::fromLatin1(decoder->name),
            .decodePath = QStringLiteral("Software"),
            .videoStreamIndex = 0,
        },
        [&packets, &nextPacket](std::stop_token) {
            FfmpegVideoPacketRead read;
            if (nextPacket < packets.size()) {
                read.packet = std::move(packets[nextPacket++]);
            } else {
                read.terminal = FfmpegVideoPacketTerminal::EndOfStream;
            }
            return read;
        },
        [&decodedFrames](std::shared_ptr<DecodedVideoFrame const> frame, FfmpegVideoStreamDiagnostics const&) {
            decodedFrames.push_back(std::move(frame));
            return true;
        },
        {}, &hardwareSelected);

    QVERIFY2(result.isSuccess(), qPrintable(result.error));
    QVERIFY(!hardwareSelected);
    QCOMPARE(decodedFrames.size(), std::size_t(2));

    auto const retainedHdr10Plus = [&decodedFrames](std::size_t index) {
        AVFrameSideData const* retained =
            av_frame_get_side_data(&decodedFrames[index]->ffmpegFrame(), AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
        if (!retained || retained->size < sizeof(AVDynamicHDRPlus)) {
            return static_cast<AVDynamicHDRPlus const*>(nullptr);
        }
        return reinterpret_cast<AVDynamicHDRPlus const*>(retained->data);
    };

    AVDynamicHDRPlus const* first = retainedHdr10Plus(0);
    QVERIFY(first);
    QCOMPARE(decodedFrames[0]->dolbyVisionBaseIsHdr10Compatible(), std::optional<bool>(true));
    QCOMPARE(first->application_version, 0);
    QCOMPARE(first->num_windows, 1);
    QCOMPARE(first->params[0].average_maxrgb.num, 3);
    QCOMPARE(first->params[0].average_maxrgb.den, 4);

    AVDynamicHDRPlus const* second = retainedHdr10Plus(1);
    QVERIFY(second);
    QCOMPARE(decodedFrames[1]->dolbyVisionBaseIsHdr10Compatible(), std::optional<bool>(true));
    QCOMPARE(second->application_version, 0);
    QCOMPARE(second->num_windows, 1);
    QCOMPARE(second->params[0].average_maxrgb.num, 1);
    QCOMPARE(second->params[0].average_maxrgb.den, 2);

    dovi->dv_version_major = 2;
    FfmpegAvPacketPtr unsupportedVersionPacket(av_packet_alloc());
    QVERIFY(unsupportedVersionPacket);
    QVERIFY(av_new_packet(unsupportedVersionPacket.get(), 2 * 2 * 3) >= 0);
    std::memset(unsupportedVersionPacket->data, 0x80, unsupportedVersionPacket->size);
    unsupportedVersionPacket->pts = 0;
    unsupportedVersionPacket->duration = 1;
    bool packetAvailable = true;
    bool unsupportedVersionHardwareSelected = false;
    std::vector<std::shared_ptr<DecodedVideoFrame const>> unsupportedVersionFrames;
    FfmpegVideoDecodeResult const unsupportedVersionResult = decodeFfmpegVideoPackets(
        {
            .input = QStringLiteral("memory:unsupported-dovi-version"),
            .firstFrameIdentity =
                {
                    .playbackGeneration = 32,
                    .decoderRevision = 1,
                    .frameId = 1,
                },
        },
        *decoder, *parameters, {1, 24}, {1, 1},
        {
            .containerFormat = QStringLiteral("rawvideo-test"),
            .decoderName = QString::fromLatin1(decoder->name),
            .decodePath = QStringLiteral("Software"),
            .videoStreamIndex = 0,
        },
        [&unsupportedVersionPacket, &packetAvailable](std::stop_token) {
            FfmpegVideoPacketRead read;
            if (packetAvailable) {
                packetAvailable = false;
                read.packet = std::move(unsupportedVersionPacket);
            } else {
                read.terminal = FfmpegVideoPacketTerminal::EndOfStream;
            }
            return read;
        },
        [&unsupportedVersionFrames](std::shared_ptr<DecodedVideoFrame const> frame,
                                    FfmpegVideoStreamDiagnostics const&) {
            unsupportedVersionFrames.push_back(std::move(frame));
            return true;
        },
        {}, &unsupportedVersionHardwareSelected);

    QVERIFY2(unsupportedVersionResult.isSuccess(), qPrintable(unsupportedVersionResult.error));
    QCOMPARE(unsupportedVersionFrames.size(), std::size_t(1));
    QCOMPARE(unsupportedVersionFrames.front()->dolbyVisionBaseIsHdr10Compatible(), std::optional<bool>());
}

void FfmpegFirstFrameTest::toneMappingSettingsRerenderRetainedFrame() {
    auto const decoded = decodeFirstVideoFrame(QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/hdr10-pq-hevc.hevc"),
                                               {.playbackGeneration = 94, .decoderRevision = 1, .frameId = 1});
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    auto graphics = createDeviceDomain();
    QVERIFY(graphics);
    auto execution = graphics->acquireExecutionScope();
    QRhi& rhi = graphics->rhi();
    DecodedVideoSource source(decoded.frame, VideoTargetReadback::Enabled);
    source.setToneMappingSettings({.peakDetectionEnabled = false});
    auto state = surfaceState(*graphics, source.contentRevision(), 100.0f, decoded.frame->geometry().visibleSize);
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Enabled);
    QRhiReadbackResult bt2446a;
    QVERIFY(captureProducer(rhi, producer, state, bt2446a));
    auto const imports = producer.inputImportCount();
    auto const configurationRevision = source.producerConfigurationRevision();
    QSignalSpy updates(&source, &RenderedVideoSource::updateRequested);
    auto settings = source.toneMappingSettings();
    settings.sdr = VideoToneMappingAlgorithm::Spline;
    source.setToneMappingSettings(settings);
    QCOMPARE(updates.count(), 1);
    state.contentRevision = source.contentRevision();
    QVERIFY(producer.needsRender(state));
    QRhiReadbackResult spline;
    QVERIFY(captureProducer(rhi, producer, state, spline));
    QVERIFY(spline.data != bt2446a.data);
    settings.sdr = VideoToneMappingAlgorithm::Bt2390;
    source.setToneMappingSettings(settings);
    state.contentRevision = source.contentRevision();
    QRhiReadbackResult bt2390;
    QVERIFY(captureProducer(rhi, producer, state, bt2390));
    QVERIFY(bt2390.data != bt2446a.data);
    // Both outputs have H=1. The actual output intent selects the saved curve.
    state.description.color.hdrPresentationActive = true;
    QVERIFY(producer.needsRender(state));
    QRhiReadbackResult hdrSpline;
    QVERIFY(captureProducer(rhi, producer, state, hdrSpline));
    QCOMPARE(hdrSpline.data, spline.data);
    settings.hdr = VideoToneMappingAlgorithm::Bt2390;
    settings.peakDetectionEnabled = true;
    source.setToneMappingSettings(settings);
    state.contentRevision = source.contentRevision();
    QRhiReadbackResult detected;
    QVERIFY(captureProducer(rhi, producer, state, detected));
    QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("measured peak")));
    settings.peakDetectionEnabled = false;
    source.setToneMappingSettings(settings);
    state.contentRevision = source.contentRevision();
    QRhiReadbackResult disabled;
    QVERIFY(captureProducer(rhi, producer, state, disabled));
    QCOMPARE(disabled.data, bt2390.data);
    QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("peak detection off")));
    QCOMPARE(producer.inputImportCount(), imports);
    QCOMPARE(source.producerConfigurationRevision(), configurationRevision);
    QCOMPARE(source.currentFrame(), decoded.frame);

    auto freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(freeFrame)> dimmer(av_frame_clone(&decoded.frame->ffmpegFrame()), freeFrame);
    QVERIFY(dimmer);
    QCOMPARE(dimmer->format, AV_PIX_FMT_YUV420P10LE);
    QVERIFY(av_frame_make_writable(dimmer.get()) >= 0);
    // A small PQ change stays below the detector's scene-cut threshold, so
    // stale smoothing history would differ from a fresh renderer.
    for (int y = 0; y < dimmer->height; ++y) {
        auto* row = reinterpret_cast<std::uint16_t*>(dimmer->data[0] + y * dimmer->linesize[0]);
        for (int x = 0; x < dimmer->width; ++x) {
            row[x] -= 5;
        }
    }
    settings.hdr = VideoToneMappingAlgorithm::Spline;
    settings.peakDetectionEnabled = true;
    source.setToneMappingSettings(settings);
    for (VideoFrameIdentity const identity : {VideoFrameIdentity{94, 2, 1}, VideoFrameIdentity{95, 1, 1}}) {
        source.setFrame(decoded.frame);
        state.contentRevision = source.contentRevision();
        QRhiReadbackResult warmup;
        QVERIFY(captureProducer(rhi, producer, state, warmup));
        QString error;
        auto changed = DecodedVideoFrame::clone(*dimmer, identity, decoded.frame->timing().timeBase, std::nullopt,
                                                std::nullopt, &error);
        QVERIFY2(changed, qPrintable(error));
        source.setFrame(changed);
        state.contentRevision = source.contentRevision();
        QRhiReadbackResult afterDiscontinuity;
        QVERIFY(captureProducer(rhi, producer, state, afterDiscontinuity));
        LibplaceboDecodedVideoProducer fresh(*graphics, source, VideoTargetReadback::Enabled);
        QRhiReadbackResult reference;
        QVERIFY(captureProducer(rhi, fresh, state, reference));
        QCOMPARE(afterDiscontinuity.data, reference.data);
    }
}

void FfmpegFirstFrameTest::hdrReferenceWhiteRerendersRetainedFrame_data() {
    QTest::addColumn<QString>("fixtureFile");
    QTest::addColumn<bool>("affected");
    QTest::newRow("pq") << QStringLiteral("hdr10-pq-hevc.hevc") << true;
    QTest::newRow("hdr10plus") << QStringLiteral("hdr10plus-hevc.hevc") << true;
    QTest::newRow("dolby") << QStringLiteral("dovi-profile81-hevc.hevc") << true;
    QTest::newRow("hlg-unchanged") << QStringLiteral("hlg-hevc.hevc") << false;
    QTest::newRow("sdr-unchanged") << QStringLiteral("sdr-rgb-first-frame.ppm") << false;
}

void FfmpegFirstFrameTest::hdrReferenceWhiteRerendersRetainedFrame() {
    QFETCH(QString, fixtureFile);
    QFETCH(bool, affected);
    auto const decoded = decodeFirstVideoFrame(QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/") + fixtureFile,
                                               {.playbackGeneration = 95, .decoderRevision = 1, .frameId = 1});
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    auto graphics = createDeviceDomain();
    QVERIFY(graphics);
    auto execution = graphics->acquireExecutionScope();
    QRhi& rhi = graphics->rhi();
    DecodedVideoSource source(decoded.frame, VideoTargetReadback::Enabled);
    source.setToneMappingSettings({.peakDetectionEnabled = false});
    QCOMPARE(source.sourceHdrReferenceWhiteNits(), 100);
    auto const configurationRevision = source.producerConfigurationRevision();
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Enabled);
    QSignalSpy updates(&source, &RenderedVideoSource::updateRequested);

    auto capture = [&](LibplaceboDecodedVideoProducer& producer, RenderedVideoSurfaceState const& state,
                       QRhiReadbackResult& readback) { return captureProducer(rhi, producer, state, readback); };

    for (float headroom : {1.0f, 4.0f, 20.0f}) {
        QRhiReadbackResult previous;
        QByteArray originalPixels;
        float originalMidtone = 0.0f;
        source.setSourceHdrReferenceWhiteNits(100);
        for (int reference : {203, 150, 100, 203}) {
            auto const revision = source.contentRevision();
            auto const updateCount = updates.count();
            source.setSourceHdrReferenceWhiteNits(reference);
            QCOMPARE(updates.count(), updateCount + 1);
            QVERIFY(source.contentRevision() != revision);
            QCOMPARE(source.producerConfigurationRevision(), configurationRevision);
            auto state = surfaceState(*graphics, source.contentRevision(), 100.0f,
                                      decoded.frame->geometry().visibleSize, headroom);
            QVERIFY(producer.needsRender(state));
            QRhiReadbackResult readback;
            QVERIFY2(capture(producer, state, readback), qPrintable(producer.diagnostics().target.fallbackReason));
            QVERIFY(!producer.needsRender(state));
            QCOMPARE(producer.inputImportCount(), 1U);
            QCOMPARE(source.currentFrame(), decoded.frame);
            if (affected) {
                auto const patches = neutralPatchPixels(readback);
                verifyNeutralPatchProperties(patches, headroom, 0.025f * headroom);
                if (previous.data.isEmpty()) {
                    originalMidtone = patches[0].red;
                    originalPixels = readback.data;
                } else if (reference == 203) {
                    QCOMPARE(readback.data, originalPixels);
                } else if (!fixtureFile.startsWith(QStringLiteral("hdr10plus"))) {
                    QVERIFY2(patches[0].red > neutralPatchPixels(previous)[0].red,
                             qPrintable(QStringLiteral("Reference %1, H=%2: low patch %3 -> %4")
                                            .arg(reference)
                                            .arg(headroom)
                                            .arg(neutralPatchPixels(previous)[0].red)
                                            .arg(patches[0].red)));
                }
                if (reference == 100 && headroom == 20.0f && fixtureFile.startsWith(QStringLiteral("hdr10-pq"))) {
                    compareNear(patches[0].red / originalMidtone, 2.03f, 0.03f);
                }
                if (fixtureFile.startsWith(QStringLiteral("hdr10plus"))) {
                    // Authored curves can respond non-monotonically to a
                    // target change. Compare a fresh renderer to prove this
                    // is library mapping, not stale state from the slider.
                    LibplaceboDecodedVideoProducer fresh(*graphics, source, VideoTargetReadback::Enabled);
                    QRhiReadbackResult freshReadback;
                    QVERIFY(capture(fresh, state, freshReadback));
                    QCOMPARE(readback.data, freshReadback.data);
                    QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("ST 2094-40")));
                }
            } else if (!previous.data.isEmpty()) {
                QCOMPARE(readback.data, previous.data);
            }
            previous = std::move(readback);
            source.setSourceHdrReferenceWhiteNits(reference);
            QCOMPARE(updates.count(), updateCount + 1);
            QVERIFY(!producer.needsRender(state));
        }
    }

    // Retain the decoded frame and producer while preference and presentation
    // capability change. Both must invalidate pixels without another import.
    source.setSourceHdrReferenceWhiteNits(100);
    auto state = surfaceState(*graphics, source.contentRevision(), 160.0f, decoded.frame->geometry().visibleSize, 5.0f);
    state.description.color.absolutePqAvailable = true;
    QRhiReadbackResult adaptive;
    QVERIFY(capture(producer, state, adaptive));
    auto const adaptiveRevision = source.contentRevision();
    auto const updateCount = updates.count();
    source.setAbsolutePqEnabled(true);
    QCOMPARE(updates.count(), updateCount + 1);
    QVERIFY(source.contentRevision() != adaptiveRevision);
    QCOMPARE(source.producerConfigurationRevision(), configurationRevision);
    state.contentRevision = source.contentRevision();
    QVERIFY(producer.needsRender(state));
    QRhiReadbackResult absolute;
    QVERIFY(capture(producer, state, absolute));
    QVERIFY(!producer.needsRender(state));
    QCOMPARE(producer.inputImportCount(), 1U);
    if (affected) {
        QVERIFY(absolute.data != adaptive.data);
    } else {
        QCOMPARE(absolute.data, adaptive.data);
    }
    source.setAbsolutePqEnabled(true);
    QCOMPARE(updates.count(), updateCount + 1);
    QVERIFY(!producer.needsRender(state));

    for (bool available : {false, true}) {
        state.description.color.absolutePqAvailable = available;
        QVERIFY(producer.needsRender(state));
        QRhiReadbackResult changedCapability;
        QVERIFY(capture(producer, state, changedCapability));
        QCOMPARE(changedCapability.data, available ? absolute.data : adaptive.data);
        QVERIFY(!producer.needsRender(state));
        QCOMPARE(producer.inputImportCount(), 1U);
        QCOMPARE(source.currentFrame(), decoded.frame);
        QCOMPARE(source.contentRevision(), state.contentRevision);
        QCOMPARE(source.producerConfigurationRevision(), configurationRevision);
    }
    source.setAbsolutePqEnabled(false);
    QCOMPARE(updates.count(), updateCount + 2);
    state.contentRevision = source.contentRevision();
    QVERIFY(producer.needsRender(state));
    QRhiReadbackResult restored;
    QVERIFY(capture(producer, state, restored));
    QCOMPARE(restored.data, adaptive.data);
    QCOMPARE(producer.inputImportCount(), 1U);
    QCOMPARE(source.currentFrame(), decoded.frame);
}

void FfmpegFirstFrameTest::absolutePqPhysicalOutput_data() { hdrReferenceWhiteRerendersRetainedFrame_data(); }

void FfmpegFirstFrameTest::absolutePqPhysicalOutput() {
    QFETCH(QString, fixtureFile);
    QFETCH(bool, affected);
    auto const decoded = decodeFirstVideoFrame(QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/") + fixtureFile,
                                               {.playbackGeneration = 96, .decoderRevision = 1, .frameId = 1});
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    auto graphics = createDeviceDomain();
    QVERIFY(graphics);
    constexpr float physicalPeakNits = 800.0f;
    auto capture = [&](float white, int sourceReference, bool enabled, bool available) {
        // Exercise the Windows absolute scRGB contract on any GPU backend:
        // the real compositor converts SDR-white-relative pixels by W / 80.
        return captureDecodedFrame(*graphics, decoded.frame, white, physicalPeakNits / white, std::nullopt, 0.0f,
                                   white / 80.0f, {}, true, false, sourceReference, enabled, available);
    };
    auto const adaptive = capture(160.0f, 100, false, true);
    QVERIFY2(adaptive.isSuccess(), qPrintable(adaptive.error));
    auto const absolute = capture(160.0f, 100, true, true);
    QVERIFY2(absolute.isSuccess(), qPrintable(absolute.error));
    auto const otherReference = capture(160.0f, 203, true, true);
    QVERIFY2(otherReference.isSuccess(), qPrintable(otherReference.error));
    QCOMPARE(absolute.readback.data, otherReference.readback.data);
    QCOMPARE(absolute.compositionReadback.data, otherReference.compositionReadback.data);
    auto const unavailable = capture(160.0f, 100, true, false);
    QVERIFY2(unavailable.isSuccess(), qPrintable(unavailable.error));
    QCOMPARE(unavailable.readback.data, adaptive.readback.data);
    QCOMPARE(unavailable.compositionReadback.data, adaptive.compositionReadback.data);

    if (!affected) {
        QCOMPARE(absolute.readback.data, adaptive.readback.data);
        QCOMPARE(absolute.compositionReadback.data, adaptive.compositionReadback.data);
        return;
    }
    QVERIFY(absolute.readback.data != adaptive.readback.data);
    if (fixtureFile == QStringLiteral("hdr10-pq-hevc.hevc")) {
        // Keep MaxCLL but match the zero-black target: black compensation
        // changes even the 50-nit patch when the peak fits.
        QString error;
        auto const maxCllOnly = withoutSideData(*decoded.frame, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, error);
        QVERIFY2(maxCllOnly, qPrintable(error));
        auto const uncompressed = captureDecodedFrame(*graphics, maxCllOnly, 200.0f, 20.0f, std::nullopt, 0.0f,
                                                      200.0f / 80.0f, {}, true, false, 100, true, true);
        QVERIFY2(uncompressed.isSuccess(), qPrintable(uncompressed.error));
        auto const patch = neutralPatchPixels(uncompressed.compositionReadback)[0];
        compareNear(patch.red, 50.0f / 80.0f, 0.02f);
        compareNear(patch.green, 50.0f / 80.0f, 0.02f);
        compareNear(patch.blue, 50.0f / 80.0f, 0.02f);
    }
    auto const otherWhite = capture(240.0f, 100, true, true);
    QVERIFY2(otherWhite.isSuccess(), qPrintable(otherWhite.error));
    QVERIFY(!absolute.compositionReadback.data.isEmpty());
    QVERIFY(!otherWhite.compositionReadback.data.isEmpty());
    for (int y = 4; y < absolute.readback.pixelSize.height() - 4; y += 8) {
        for (int x = 4; x < absolute.readback.pixelSize.width() - 4; x += 8) {
            auto const first = pixel(absolute.compositionReadback, x, y);
            auto const second = pixel(otherWhite.compositionReadback, x, y);
            // Two FP16 render targets round independently; compare absolute
            // scRGB values, whose peak here is 800 / 80 = 10.
            compareNear(second.red, first.red, 0.03f);
            compareNear(second.green, first.green, 0.03f);
            compareNear(second.blue, first.blue, 0.03f);
        }
    }
}

void FfmpegFirstFrameTest::hdrInputAcceptance_data() {
    QTest::addColumn<QString>("fixtureStem");
    QTest::addColumn<QString>("expectedTransfer");
    QTest::addColumn<int>("formatKind");

    QTest::newRow("static-pq") << QStringLiteral("hdr10-pq-hevc") << QStringLiteral("smpte2084")
                               << static_cast<int>(HdrFixtureKind::StaticPq);
    QTest::newRow("hlg") << QStringLiteral("hlg-hevc") << QStringLiteral("arib-std-b67")
                         << static_cast<int>(HdrFixtureKind::Hlg);
    QTest::newRow("hdr10plus") << QStringLiteral("hdr10plus-hevc") << QStringLiteral("smpte2084")
                               << static_cast<int>(HdrFixtureKind::Hdr10Plus);
    QTest::newRow("dolby-vision-profile-8.1") << QStringLiteral("dovi-profile81-hevc") << QStringLiteral("smpte2084")
                                              << static_cast<int>(HdrFixtureKind::DolbyVision);
}

void FfmpegFirstFrameTest::hdrInputAcceptance() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This test requires a supported graphics domain");
#else
    QFETCH(QString, fixtureStem);
    QFETCH(QString, expectedTransfer);
    QFETCH(int, formatKind);
    auto const kind = static_cast<HdrFixtureKind>(formatKind);

    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/%1.hevc").arg(fixtureStem);
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/%1.toml").arg(fixtureStem);
    QByteArray const declaredHash = expectedFixtureHash(manifest);
    QVERIFY2(!declaredHash.isEmpty(), "Fixture manifest has no valid SHA-256");
    QCOMPARE(fixtureHash(fixture), declaredHash);

    std::vector<std::shared_ptr<DecodedVideoFrame const>> frames;
    std::uint64_t const playbackGeneration = 40U + static_cast<std::uint64_t>(formatKind);
    FfmpegVideoDecodeResult const decoded = decodeVideoFrames(
        {
            .input = fixture,
            .firstFrameIdentity =
                {
                    .playbackGeneration = playbackGeneration,
                    .decoderRevision = 1,
                    .frameId = 1,
                },
        },
        [&frames](std::shared_ptr<DecodedVideoFrame const> frame, FfmpegVideoStreamDiagnostics const&) {
            frames.push_back(std::move(frame));
            return true;
        });

    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    QVERIFY(decoded.endOfStream);
    QVERIFY(!decoded.stopped);
    QCOMPARE(decoded.framesDecoded, 4U);
    QCOMPARE(frames.size(), std::size_t(4));
    QVERIFY(decoded.diagnostics.containerFormat.contains(QStringLiteral("hevc"), Qt::CaseInsensitive));
    QCOMPARE(decoded.diagnostics.decoderName, QStringLiteral("hevc"));
    QCOMPARE(decoded.diagnostics.decodePath, QStringLiteral("Software"));
    QVERIFY(!decoded.diagnostics.hardwareAccelerated);

    for (std::size_t index = 0; index < frames.size(); ++index) {
        DecodedVideoFrame const& frame = *frames[index];
        QCOMPARE(frame.identity().playbackGeneration, playbackGeneration);
        QCOMPARE(frame.identity().frameId, 1U + index);
        QCOMPARE(frame.geometry().visibleSize, QSize(256, 144));
        QCOMPARE(frame.storage().kind, VideoFrameStorageKind::SoftwarePlanes);
        QCOMPARE(frame.storage().softwareFormat, QStringLiteral("yuv420p10le"));
        QCOMPARE(frame.signal().componentDepth, 10);
        QCOMPARE(frame.signal().colorPrimaries, QStringLiteral("bt2020"));
        QCOMPARE(frame.signal().transferFunction, expectedTransfer);
        QCOMPARE(frame.signal().matrixCoefficients, QStringLiteral("bt2020nc"));
        QCOMPARE(frame.signal().colorRange, QStringLiteral("tv"));
        QCOMPARE(frame.signal().chromaLocation, QStringLiteral("left"));
        QCOMPARE(frame.timing().durationMicroseconds(), std::optional<std::int64_t>(250'000));
    }

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
    constexpr float referenceWhiteNits = 100.0f;
    constexpr float targetPeakHeadroom = 6.0f;
    DecodedFrameCapture const capture =
        captureDecodedFrame(*graphics, frames.front(), referenceWhiteNits, targetPeakHeadroom);
    QVERIFY2(capture.isSuccess(), qPrintable(capture.error));
    QCOMPARE(capture.readback.pixelSize, QSize(256, 144));
    QCOMPARE(capture.input.path, VideoFrameImportPath::SoftwareUpload);
    if (kind == HdrFixtureKind::Hdr10Plus) {
        QVERIFY(capture.producer.colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")));
        QVERIFY(capture.producer.colorPolicy.contains(QStringLiteral("HDR10+ source OOTF")));
    } else if (kind == HdrFixtureKind::Hlg) {
        QCOMPARE(capture.producer.colorPolicy, QStringLiteral("Spline tone map · perceptual gamut map · "
                                                              "inverse mapping off · peak detection off · dither off"));
    } else {
        QVERIFY(capture.producer.colorPolicy.contains(QStringLiteral("Spline tone map")));
    }
    std::array<FloatPixel, 4> const patches = neutralPatchPixels(capture.readback);
    verifyNeutralPatchProperties(patches, targetPeakHeadroom, kind == HdrFixtureKind::DolbyVision ? 0.12f : 0.025f);

    DecodedFrameCapture const sdrCapture = captureDecodedFrame(*graphics, frames.front(), 203.0f, 1.0f, std::nullopt,
                                                               0.0f, std::nullopt, {}, true, false, 100);
    QVERIFY2(sdrCapture.isSuccess(), qPrintable(sdrCapture.error));
    std::array<FloatPixel, 4> const sdrPatches = neutralPatchPixels(sdrCapture.readback);
    verifyNeutralPatchProperties(sdrPatches, 1.0f, kind == HdrFixtureKind::DolbyVision ? 0.12f : 0.025f);

    auto const sideData = [](DecodedVideoFrame const& frame, AVFrameSideDataType type) {
        return av_frame_get_side_data(&frame.ffmpegFrame(), type);
    };

    for (int sourceReference : {100, 203}) {
        for (bool knownBlack : {false, true}) {
            std::optional<DecodedFrameCapture> previous;
            for (float headroom : {1.0f, std::nextafter(1.0f, 2.0f), 1.0001f, 1.001f, 1.01f, 1.1f, 4.0f}) {
                auto capture = captureDecodedFrame(*graphics, frames.front(), 203.0f, headroom, std::nullopt, 0.0f,
                                                   1.0f, {}, knownBlack, false, sourceReference);
                QVERIFY2(capture.isSuccess(), qPrintable(capture.error));
                if (previous && headroom > 1.0001f && headroom < 4.0f) {
                    QCOMPARE(capture.producer.colorPolicy, previous->producer.colorPolicy);
                    QCOMPARE(capture.input.metadataPath, previous->input.metadataPath);
                    float const tolerance = headroom <= 1.001f ? 0.006f : (headroom <= 1.01f ? 0.025f : 0.18f);
                    for (int y = 4; y < capture.readback.pixelSize.height() - 4; y += 8) {
                        for (int x = 4; x < capture.readback.pixelSize.width() - 4; x += 8) {
                            auto const before = pixel(previous->readback, x, y);
                            auto const after = pixel(capture.readback, x, y);
                            compareNear(after.red, before.red, tolerance);
                            compareNear(after.green, before.green, tolerance);
                            compareNear(after.blue, before.blue, tolerance);
                            auto const composed = pixel(capture.compositionReadback, x, y);
                            compareNear(composed.red, after.red, 0.003f);
                            compareNear(composed.green, after.green, 0.003f);
                            compareNear(composed.blue, after.blue, 0.003f);
                        }
                    }
                }
                previous = std::move(capture);
            }
        }
    }

    if (kind == HdrFixtureKind::StaticPq || kind == HdrFixtureKind::Hdr10Plus) {
        constexpr float firstReferenceWhiteNits = 160.0f;
        constexpr float secondReferenceWhiteNits = 240.0f;
#ifdef Q_OS_WIN
        constexpr float firstCompositionScale = firstReferenceWhiteNits / 80.0f;
        constexpr float secondCompositionScale = secondReferenceWhiteNits / 80.0f;
        constexpr float expectedCompositionRatio = secondReferenceWhiteNits / firstReferenceWhiteNits;
#else
        constexpr float firstCompositionScale = 1.0f;
        constexpr float secondCompositionScale = 1.0f;
        constexpr float expectedCompositionRatio = 1.0f;
#endif
        DecodedFrameCapture const firstWhiteCapture =
            captureDecodedFrame(*graphics, frames.front(), firstReferenceWhiteNits, targetPeakHeadroom, std::nullopt,
                                0.0f, firstCompositionScale);
        DecodedFrameCapture const secondWhiteCapture =
            captureDecodedFrame(*graphics, frames.front(), secondReferenceWhiteNits, targetPeakHeadroom, std::nullopt,
                                0.0f, secondCompositionScale);
        QVERIFY2(firstWhiteCapture.isSuccess(), qPrintable(firstWhiteCapture.error));
        QVERIFY2(secondWhiteCapture.isSuccess(), qPrintable(secondWhiteCapture.error));
        QVERIFY(!firstWhiteCapture.compositionReadback.data.isEmpty());
        QVERIFY(!secondWhiteCapture.compositionReadback.data.isEmpty());
        std::array<FloatPixel, 4> const firstWhiteSurface = neutralPatchPixels(firstWhiteCapture.readback);
        std::array<FloatPixel, 4> const secondWhiteSurface = neutralPatchPixels(secondWhiteCapture.readback);
        std::array<FloatPixel, 4> const firstWhiteComposition =
            neutralPatchPixels(firstWhiteCapture.compositionReadback);
        std::array<FloatPixel, 4> const secondWhiteComposition =
            neutralPatchPixels(secondWhiteCapture.compositionReadback);
        for (std::size_t index = 0; index < firstWhiteSurface.size(); ++index) {
            compareNear(secondWhiteSurface[index].red, firstWhiteSurface[index].red, 0.01f);
            compareNear(firstWhiteComposition[index].red, firstWhiteSurface[index].red * firstCompositionScale, 0.04f);
            compareNear(secondWhiteComposition[index].red, secondWhiteSurface[index].red * secondCompositionScale,
                        0.04f);
            compareNear(secondWhiteComposition[index].red, firstWhiteComposition[index].red * expectedCompositionRatio,
                        0.04f);
        }
    }

    if (kind == HdrFixtureKind::StaticPq) {
        QVERIFY(sdrCapture.producer.colorPolicy.contains(QStringLiteral("BT.2446A EETF")));
        QVERIFY(sdrCapture.producer.colorPolicy.contains(QStringLiteral("MaxCLL 1000 nits")));
        AVFrameSideData const* masteringSideData = sideData(*frames.front(), AV_FRAME_DATA_MASTERING_DISPLAY_METADATA);
        QVERIFY(masteringSideData);
        QVERIFY(masteringSideData->size >= sizeof(AVMasteringDisplayMetadata));
        auto const* mastering = reinterpret_cast<AVMasteringDisplayMetadata const*>(masteringSideData->data);
        QVERIFY(mastering->has_luminance);
        compareNear(static_cast<float>(av_q2d(mastering->max_luminance)), 1000.0f, 0.01f);
        compareNear(static_cast<float>(av_q2d(mastering->min_luminance)), 0.005f, 0.0001f);

        AVFrameSideData const* lightSideData = sideData(*frames.front(), AV_FRAME_DATA_CONTENT_LIGHT_LEVEL);
        QVERIFY(lightSideData);
        QVERIFY(lightSideData->size >= sizeof(AVContentLightMetadata));
        auto const* light = reinterpret_cast<AVContentLightMetadata const*>(lightSideData->data);
        QCOMPARE(light->MaxCLL, 1000U);
        QCOMPARE(light->MaxFALL, 400U);

        // Compare the explicit peak to the compatibility fallback at the
        // same black point, independently of mastering metadata.
        QString error;
        auto const maxCllOnly = withoutSideData(*frames.front(), AV_FRAME_DATA_MASTERING_DISPLAY_METADATA, error);
        QVERIFY2(maxCllOnly, qPrintable(error));
        auto const metadataLessFrame = withoutSideData(*maxCllOnly, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, error);
        QVERIFY2(metadataLessFrame, qPrintable(error));

        auto const maxCllSdrCapture = captureDecodedFrame(*graphics, maxCllOnly, 203.0f, 1.0f, std::nullopt, 0.0f,
                                                          std::nullopt, {}, true, false, 100);
        QVERIFY2(maxCllSdrCapture.isSuccess(), qPrintable(maxCllSdrCapture.error));
        QVERIFY(maxCllSdrCapture.producer.colorPolicy.contains(QStringLiteral("MaxCLL 1000 nits")));
        DecodedFrameCapture const metadataLessCapture = captureDecodedFrame(
            *graphics, metadataLessFrame, 203.0f, 1.0f, std::nullopt, 0.0f, std::nullopt, {}, true, false, 100);
        QVERIFY2(metadataLessCapture.isSuccess(), qPrintable(metadataLessCapture.error));
        QVERIFY(metadataLessCapture.producer.colorPolicy.contains(QStringLiteral("BT.2446A")));
        QVERIFY(metadataLessCapture.producer.colorPolicy.contains(
            QStringLiteral("explicit PQ compatibility fallback 1000 nits")));
        std::array<FloatPixel, 4> const metadataLessPatches = neutralPatchPixels(metadataLessCapture.readback);
        verifyNeutralPatchProperties(metadataLessPatches, 1.0f);
        auto const maxCllSdrPatches = neutralPatchPixels(maxCllSdrCapture.readback);
        for (std::size_t index = 0; index < metadataLessPatches.size(); ++index) {
            compareNear(metadataLessPatches[index].red, maxCllSdrPatches[index].red, 0.015f);
        }

        auto const maxCllHdrCapture =
            captureDecodedFrame(*graphics, maxCllOnly, referenceWhiteNits, targetPeakHeadroom);
        QVERIFY2(maxCllHdrCapture.isSuccess(), qPrintable(maxCllHdrCapture.error));
        QVERIFY(maxCllHdrCapture.producer.colorPolicy.contains(QStringLiteral("MaxCLL 1000 nits")));
        DecodedFrameCapture const metadataLessHdrCapture =
            captureDecodedFrame(*graphics, metadataLessFrame, referenceWhiteNits, targetPeakHeadroom);
        QVERIFY2(metadataLessHdrCapture.isSuccess(), qPrintable(metadataLessHdrCapture.error));
        QVERIFY(metadataLessHdrCapture.producer.colorPolicy.contains(QStringLiteral("Spline tone map")));
        QVERIFY(metadataLessHdrCapture.producer.colorPolicy.contains(
            QStringLiteral("explicit PQ compatibility fallback 1000 nits")));
        std::array<FloatPixel, 4> const metadataLessHdrPatches = neutralPatchPixels(metadataLessHdrCapture.readback);
        auto const maxCllHdrPatches = neutralPatchPixels(maxCllHdrCapture.readback);
        for (std::size_t index = 0; index < metadataLessHdrPatches.size(); ++index) {
            compareNear(metadataLessHdrPatches[index].red, maxCllHdrPatches[index].red, 0.01f);
        }
        // API 387 honors the fixture's 0.005-nit mastering black; 360 ignores it.
        if constexpr (PL_API_VER == 387) {
            compareNear(patches[1].red, 0.98443f, 0.01f);
            compareNear(patches[2].red, 1.95317f, 0.01f);
        } else {
            for (std::size_t index = 0; index < patches.size(); ++index) {
                compareNear(patches[index].red, maxCllHdrPatches[index].red, 0.01f);
            }
        }

    } else if (kind == HdrFixtureKind::Hlg) {
        QVERIFY(sdrCapture.producer.colorPolicy.contains(QStringLiteral("BT.2446A EETF")));
        for (auto const& frame : frames) {
            QVERIFY(!sideData(*frame, AV_FRAME_DATA_DYNAMIC_HDR_PLUS));
            QVERIFY(!sideData(*frame, AV_FRAME_DATA_DOVI_METADATA));
            QVERIFY(!sideData(*frame, AV_FRAME_DATA_DOVI_RPU_BUFFER));
        }

        constexpr float secondReferenceWhiteNits = 203.0f;
        constexpr float physicalPeakNits = 600.0f;
        constexpr float secondTargetHeadroom = physicalPeakNits / secondReferenceWhiteNits;
        DecodedFrameCapture const secondCapture =
            captureDecodedFrame(*graphics, frames.front(), secondReferenceWhiteNits, secondTargetHeadroom);
        QVERIFY2(secondCapture.isSuccess(), qPrintable(secondCapture.error));
        std::array<FloatPixel, 4> const secondPatches = neutralPatchPixels(secondCapture.readback);
        verifyNeutralPatchProperties(secondPatches, secondTargetHeadroom);

        float const firstMidtoneRatio = patches[1].red / patches.back().red;
        float const secondMidtoneRatio = secondPatches[1].red / secondPatches.back().red;
        QVERIFY2(std::abs(firstMidtoneRatio - secondMidtoneRatio) > 0.01f,
                 "HLG target change did not alter the captured OOTF response");
    } else if (kind == HdrFixtureKind::Hdr10Plus) {
        std::array<double, 4> averageMaxRgb{};
        for (std::size_t index = 0; index < frames.size(); ++index) {
            AVFrameSideData const* dynamic = sideData(*frames[index], AV_FRAME_DATA_DYNAMIC_HDR_PLUS);
            QVERIFY(dynamic);
            QVERIFY(dynamic->size >= sizeof(AVDynamicHDRPlus));
            auto const* metadata = reinterpret_cast<AVDynamicHDRPlus const*>(dynamic->data);
            // FFmpeg's parsed T.35 helper starts after the country/provider
            // envelope, so decoder-produced frame metadata leaves this zero.
            QCOMPARE(metadata->itu_t_t35_country_code, std::uint8_t(0));
            QCOMPARE(metadata->application_version, 1);
            QCOMPARE(metadata->num_windows, 1);
            compareNear(static_cast<float>(av_q2d(metadata->targeted_system_display_maximum_luminance)), 600.0f, 0.01f);
            averageMaxRgb[index] = av_q2d(metadata->params[0].average_maxrgb);
        }
        compareNear(static_cast<float>(averageMaxRgb[0]), 0.10f, 0.0001f);
        compareNear(static_cast<float>(averageMaxRgb[1]), 0.10f, 0.0001f);
        compareNear(static_cast<float>(averageMaxRgb[2]), 0.05f, 0.0001f);
        compareNear(static_cast<float>(averageMaxRgb[3]), 0.05f, 0.0001f);
        QVERIFY(averageMaxRgb[1] > averageMaxRgb[2]);
        QVERIFY(capture.input.metadataPath.contains(QStringLiteral("HDR10+ scene-luminance subset available "
                                                                   "on mapped frame")));
        QVERIFY2(sdrCapture.producer.colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")),
                 qPrintable(sdrCapture.producer.colorPolicy));
        QVERIFY(sdrCapture.producer.colorPolicy.contains(QStringLiteral("HDR10+ source OOTF")));
        // Scalar ST 2094-40 predictions, normalized by 100 nits, not 203.
        // API 387 uses the authored scene average even without peak detection.
        // See docs/research/2026-12-18-dependency-upgrades.md.
        static_assert(PL_API_VER == 360 || PL_API_VER == 387, "Review PQ and HDR10+ fixture predictions");
        constexpr auto expected = PL_API_VER == 387 ? std::array{0.028142f, 0.116906f, 0.220346f, 0.504811f}
                                                    : std::array{0.118621f, 0.392108f, 0.619196f, 0.885629f};
        for (std::size_t index = 0; index < expected.size(); ++index) {
            compareNear(sdrPatches[index].red, expected[index], 0.025f);
        }

        constexpr float secondReferenceWhiteNits = 200.0f;
        constexpr float secondTargetHeadroom = targetPeakHeadroom;
        DecodedFrameCapture const secondCapture =
            captureDecodedFrame(*graphics, frames.front(), secondReferenceWhiteNits, secondTargetHeadroom);
        QVERIFY2(secondCapture.isSuccess(), qPrintable(secondCapture.error));
        QVERIFY(secondCapture.producer.colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")));
        QVERIFY(secondCapture.producer.colorPolicy.contains(QStringLiteral("HDR10+ source OOTF")));
        std::array<FloatPixel, 4> const secondPatches = neutralPatchPixels(secondCapture.readback);
        verifyNeutralPatchProperties(secondPatches, secondTargetHeadroom);
        for (std::size_t index = 0; index < patches.size(); ++index) {
            compareNear(secondPatches[index].red, patches[index].red, 0.01f);
        }

        DecodedFrameCapture const positiveMinimumCapture =
            captureDecodedFrame(*graphics, frames.front(), referenceWhiteNits, targetPeakHeadroom, std::nullopt, 5.0f);
        QVERIFY2(positiveMinimumCapture.isSuccess(), qPrintable(positiveMinimumCapture.error));
        std::array<FloatPixel, 4> const positiveMinimumPatches = neutralPatchPixels(positiveMinimumCapture.readback);
        QVERIFY2(std::abs(patches.front().red - positiveMinimumPatches.front().red) > 0.001f,
                 "A positive physical target minimum did not change the darkest captured patch");
    } else {
        QVERIFY(sdrCapture.producer.colorPolicy.contains(QStringLiteral("BT.2446A EETF")));
        QVERIFY(sdrCapture.producer.colorPolicy.contains(QStringLiteral("Dolby Vision")));
        for (auto const& frame : frames) {
            QVERIFY(sideData(*frame, AV_FRAME_DATA_DOVI_RPU_BUFFER));
            QVERIFY(sideData(*frame, AV_FRAME_DATA_DOVI_METADATA));
        }
        QVERIFY(capture.input.metadataPath.contains(QStringLiteral("Dolby Vision reshape mapped by libplacebo")));
    }
#endif
}

void FfmpegFirstFrameTest::nominalSdrTargetPreservesWcg() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This test requires a supported graphics domain");
#else
    auto const freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(freeFrame)> source(av_frame_alloc(), freeFrame);
    QVERIFY(source);
    source->format = AV_PIX_FMT_RGB24;
    source->width = 4;
    source->height = 4;
    source->color_primaries = AVCOL_PRI_SMPTE432;
    source->color_trc = AVCOL_TRC_SMPTE2084;
    source->colorspace = AVCOL_SPC_RGB;
    source->color_range = AVCOL_RANGE_JPEG;
    source->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
    QVERIFY(av_frame_get_buffer(source.get(), 0) >= 0);
    QVERIFY(av_frame_make_writable(source.get()) >= 0);

    auto const pqCode = [](float nits) {
        return static_cast<std::uint8_t>(std::lround(255.0f * pl_hdr_rescale(PL_HDR_NITS, PL_HDR_PQ, nits)));
    };
    for (int y = 0; y < source->height; ++y) {
        std::uint8_t* const row = source->data[0] + y * source->linesize[0];
        for (int x = 0; x < source->width; ++x) {
            row[x * 3] = x == 0 ? 0 : pqCode(x == 1 ? 50.0f : 100.0f);
            row[x * 3 + 1] = 0;
            row[x * 3 + 2] = 0;
        }
    }

    AVFrameSideData* const lightSideData =
        av_frame_new_side_data(source.get(), AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata));
    QVERIFY(lightSideData);
    std::memset(lightSideData->data, 0, lightSideData->size);
    auto* const light = reinterpret_cast<AVContentLightMetadata*>(lightSideData->data);
    light->MaxCLL = 100;

    QString cloneError;
    std::shared_ptr<DecodedVideoFrame const> const frame =
        DecodedVideoFrame::clone(*source,
                                 {
                                     .playbackGeneration = 95,
                                     .decoderRevision = 1,
                                     .frameId = 1,
                                 },
                                 {1, 24}, std::nullopt, std::nullopt, &cloneError);
    QVERIFY2(frame, qPrintable(cloneError));

    ColorPrimaries const displayP3{
        .red = {0.680f, 0.320f},
        .green = {0.265f, 0.690f},
        .blue = {0.150f, 0.060f},
        .white = {0.3127f, 0.3290f},
    };
    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
    DecodedFrameCapture const capture = captureDecodedFrame(*graphics, frame, PL_COLOR_SDR_WHITE, 1.0f, displayP3, 0.0f,
                                                            std::nullopt, {}, true, false, 100);
    QVERIFY2(capture.isSuccess(), qPrintable(capture.error));

    pl_raw_primaries const p3{
        .red = {displayP3.red.x, displayP3.red.y},
        .green = {displayP3.green.x, displayP3.green.y},
        .blue = {displayP3.blue.x, displayP3.blue.y},
        .white = {displayP3.white.x, displayP3.white.y},
    };
    pl_matrix3x3 const bt709ToP3 =
        pl_get_color_mapping_matrix(pl_raw_primaries_get(PL_COLOR_PRIM_BT_709), &p3, PL_INTENT_RELATIVE_COLORIMETRIC);
    auto const targetRgb = [&bt709ToP3](FloatPixel const& sample) {
        std::array values{sample.red, sample.green, sample.blue};
        pl_matrix3x3_apply(&bt709ToP3, values.data());
        return values;
    };

    std::array<float, 3> const black = targetRgb(pixel(capture.readback, 0, 2));
    std::array<float, 3> const shadow = targetRgb(pixel(capture.readback, 1, 2));
    std::array<float, 3> const white = targetRgb(pixel(capture.readback, 3, 2));
    compareNear(black[0], 0.0f, 0.002f);
    compareNear(black[1], 0.0f, 0.002f);
    compareNear(black[2], 0.0f, 0.002f);
    compareNear(shadow[0], 0.5f, 0.02f);
    compareNear(shadow[1], 0.0f, 0.02f);
    compareNear(shadow[2], 0.0f, 0.02f);
    compareNear(white[0], 1.0f, 0.03f);
    compareNear(white[1], 0.0f, 0.03f);
    compareNear(white[2], 0.0f, 0.03f);
    QVERIFY(pixel(capture.readback, 3, 2).red > 1.1f);
#endif
}

void FfmpegFirstFrameTest::finalColorEncoding_data() {
    QTest::addColumn<bool>("d50White");
    QTest::addColumn<bool>("unorm8");
    QTest::addColumn<int>("encoding");
    QTest::addColumn<float>("scale");
    QTest::newRow("P3-D65-fp16") << false << false << 1 << 1.0f;
    QTest::newRow("P3-D50-CAT16-fp16") << true << false << 1 << 1.0f;
    QTest::newRow("P3-D65-unorm8") << false << true << 1 << 1.0f;
    QTest::newRow("P3-D50-CAT16-unorm8") << true << true << 1 << 1.0f;
    QTest::newRow("sRGB-fp16") << false << false << 0 << 1.0f;
    QTest::newRow("sRGB-unorm8") << false << true << 0 << 1.0f;
    QTest::newRow("extended-linear") << false << false << 2 << 1.0f;
    QTest::newRow("scRGB-white-scale") << false << false << 2 << 2.5f;
    QTest::newRow("BT2020-PQ") << false << false << 3 << 1.0f;
}

void FfmpegFirstFrameTest::finalColorEncoding() {
    QFETCH(bool, d50White);
    QFETCH(bool, unorm8);
    QFETCH(int, encoding);
    QFETCH(float, scale);
    auto graphics = createDeviceDomain();
    QVERIFY(graphics);
    auto execution = graphics->acquireExecutionScope();
    QRhi& rhi = graphics->rhi();
    // P3 red genuinely requires signed, extended BT.709 coordinates.
    constexpr std::array<FloatPixel, 10> pixels{{
        {0, 0, 0, 1},
        {1, 1, 1, 1},
        {.18f, .18f, .18f, 1},
        {1.224940176f, -.042056955f, -.019637555f, 1},
        {1, 0, 0, 1},
        {.18f, .18f, .18f, 1},
        {.18f, .18f, .18f, 1},
        {.18f, .18f, .18f, 1},
        {4.899760704f, -.168227820f, -.078550220f, 1},
        {8, 8, 8, 1}, // Above the PQ composition peak, but not clipped in scRGB.
    }};
    constexpr QSize size{pixels.size(), 1};
    std::array<qfloat16, 4 * pixels.size()> videoData;
    for (std::size_t i = 0; i < pixels.size(); ++i) {
        videoData[4 * i] = qfloat16(pixels[i].red);
        videoData[4 * i + 1] = qfloat16(pixels[i].green);
        videoData[4 * i + 2] = qfloat16(pixels[i].blue);
        videoData[4 * i + 3] = qfloat16(1.0f);
    }
    QByteArray uiData(4 * size.width(), '\0');
    QByteArray subtitleData(4 * size.width(), '\0');
    auto const write = [](QByteArray& data, int x, std::array<int, 4> rgba) {
        for (int c = 0; c < 4; ++c) {
            data[4 * x + c] = static_cast<char>(rgba[c]);
        }
    };
    write(uiData, 5, {128, 128, 128, 255});
    write(uiData, 6, {64, 128, 192, 255});
    write(subtitleData, 7, {0, 0, 128, 128}); // Premultiplied, half-alpha blue.

    std::unique_ptr<QRhiTexture> video(rhi.newTexture(QRhiTexture::RGBA16F, size, 1));
    std::unique_ptr<QRhiTexture> ui(rhi.newTexture(QRhiTexture::RGBA8, size, 1));
    std::unique_ptr<QRhiTexture> subtitle(rhi.newTexture(QRhiTexture::RGBA8, size, 1));
    std::unique_ptr<QRhiTexture> output(rhi.newTexture(unorm8 ? QRhiTexture::RGBA8 : QRhiTexture::RGBA16F, size, 1,
                                                       QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    QVERIFY(video->create() && ui->create() && subtitle->create() && output->create());
    QRhiTextureRenderTargetDescription const desc{QRhiColorAttachment(output.get())};
    std::unique_ptr<QRhiTextureRenderTarget> target(rhi.newTextureRenderTarget(desc));
    std::unique_ptr<QRhiRenderPassDescriptor> pass(target->newCompatibleRenderPassDescriptor());
    target->setRenderPassDescriptor(pass.get());
    QVERIFY(target->create());
    HdrCompositor compositor(rhi);
    QCOMPARE(compositor.initialize(*pass, video.get(), subtitle.get(), *ui), HdrCompositor::ResourceResult::Ready);
    ColorPrimaries const primaries{{.68f, .32f},
                                   {.265f, .69f},
                                   {.15f, .06f},
                                   d50White ? ColorChromaticity{.3457f, .3585f} : ColorChromaticity{.3127f, .329f}};
    HdrCompositorParameters params;
    params.viewportSize = {size.width(), 1};
    params.videoSize = params.viewportSize;
    params.outputEncoding = static_cast<float>(encoding);
    params.pqPeakHeadroom = 4.0f;
    params.sdrScale = scale;
    params.ndcYUp = rhi.isYUpInNDC() ? 1.0f : 0.0f;
    params.subtitleBrightness = 1.0f;
    params.setOutputPrimaries(encoding == 1 ? primaries : encoding == 3 ? bt2020ColorPrimaries : srgbColorPrimaries);
    QRhiCommandBuffer* commands = nullptr;
    QCOMPARE(rhi.beginOffscreenFrame(&commands), QRhi::FrameOpSuccess);
    auto* uploads = rhi.nextResourceUpdateBatch();
    auto const upload = [uploads](QRhiTexture* texture, QByteArray const& bytes) {
        uploads->uploadTexture(texture, QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                            0, 0, QRhiTextureSubresourceUploadDescription(bytes))));
    };
    upload(video.get(), QByteArray(reinterpret_cast<char const*>(videoData.data()), sizeof(videoData)));
    upload(ui.get(), uiData);
    upload(subtitle.get(), subtitleData);
    commands->resourceUpdate(uploads);
    compositor.render(*commands, *target, size, params);
    QRhiReadbackResult readback;
    bool completed = false;
    readback.completed = [&] { completed = true; };
    auto* read = rhi.nextResourceUpdateBatch();
    read->readBackTexture(QRhiReadbackDescription(output.get()), &readback);
    commands->resourceUpdate(read);
    QCOMPARE(rhi.endOffscreenFrame(), QRhi::FrameOpSuccess);
    QVERIFY(completed);

    // Independent RGB->XYZ/CAT16/XYZ->RGB calculation from the published
    // chromaticities, not a matrix returned by the production library.
    std::array<std::array<float, 3>, 3> const d65{
        {{.822461969f, .177538031f, 0}, {.033194199f, .966805801f, 0}, {.017082631f, .072397441f, .910519929f}}};
    std::array<std::array<float, 3>, 3> const d50{{{.749887293f, .233530372f, .016582334f},
                                                   {.024704439f, .954449747f, .020845815f},
                                                   {.014613920f, .052655350f, .932730730f}}};
    std::array<std::array<float, 3>, 3> const bt2020{{{.627403896f, .329283038f, .043313066f},
                                                      {.069097289f, .919540395f, .011362316f},
                                                      {.016391439f, .088013308f, .895595253f}}};
    std::array<std::array<float, 3>, 3> const identity{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    auto const& matrix = encoding == 1 ? (d50White ? d50 : d65) : encoding == 3 ? bt2020 : identity;
    auto const encode = [encoding, pqPeak = params.pqPeakHeadroom](float v) {
        if (encoding == 2) {
            return v;
        }
        if (encoding == 3) {
            double const p = std::pow(std::clamp(v, 0.0f, pqPeak) * 203.0 / 10000, 2610.0 / 16384);
            return float(std::pow((3424.0 / 4096 + 2413.0 / 128 * p) / (1 + 2392.0 / 128 * p), 2523.0 / 32));
        }
        v = std::clamp(v, 0.0f, 1.0f);
        if (encoding == 1) {
            return std::pow(v, 1.0f / 2.2f);
        }
        return v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - .055f;
    };
    auto const decodeSrgb = [](float encoded) {
        return encoded <= .04045f ? encoded / 12.92f : std::pow((encoded + .055f) / 1.055f, 2.4f);
    };
    auto const captured = [&](int x) {
        if (!unorm8) {
            return pixel(readback, x, 0);
        }
        auto const* rgba = reinterpret_cast<unsigned char const*>(readback.data.constData()) + 4 * x;
        return FloatPixel{rgba[0] / 255.0f, rgba[1] / 255.0f, rgba[2] / 255.0f, rgba[3] / 255.0f};
    };
    float const tolerance = unorm8 ? 2.0f / 255 : .003f;
    for (int x = 0; x < size.width(); ++x) {
        std::array<float, 3> linear{pixels[x].red, pixels[x].green, pixels[x].blue};
        if (x == 5) {
            linear.fill(decodeSrgb(128.0f / 255.0f));
        }
        if (x == 6) {
            linear = {decodeSrgb(64.0f / 255), decodeSrgb(128.0f / 255), decodeSrgb(192.0f / 255)};
        }
        if (x == 7) {
            float const alpha = 128.0f / 255;
            linear = {.18f * (1 - alpha), .18f * (1 - alpha), alpha + .18f * (1 - alpha)};
        }
        auto const actual = captured(x);
        std::array const channels{actual.red, actual.green, actual.blue};
        for (int c = 0; c < 3; ++c) {
            float sum = 0;
            for (int j = 0; j < 3; ++j) {
                sum += matrix[c][j] * linear[j];
            }
            compareNear(channels[c], encode(sum * scale), std::max(tolerance, std::abs(sum * scale) * .001f));
        }
        compareNear(actual.alpha, 1.0f, .001f);
    }
    if (!d50White && encoding == 1) {
        compareNear(captured(3).red, 1.0f, .002f);
        compareNear(captured(3).green, 0.0f, .003f);
    }
}

void FfmpegFirstFrameTest::wcgSdrRetainedFrameTargetChanges() {
    auto const freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(freeFrame)> avFrame(av_frame_alloc(), freeFrame);
    QVERIFY(avFrame);
    avFrame->format = AV_PIX_FMT_RGB24;
    avFrame->width = avFrame->height = 4;
    avFrame->color_primaries = AVCOL_PRI_SMPTE432;
    avFrame->color_trc = AVCOL_TRC_IEC61966_2_1;
    avFrame->colorspace = AVCOL_SPC_RGB;
    avFrame->color_range = AVCOL_RANGE_JPEG;
    QVERIFY(av_frame_get_buffer(avFrame.get(), 0) >= 0);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            auto* rgb = avFrame->data[0] + y * avFrame->linesize[0] + 3 * x;
            rgb[0] = 255;
            rgb[1] = rgb[2] = 0;
        }
    }
    auto frame = DecodedVideoFrame::clone(*avFrame, {.playbackGeneration = 100, .decoderRevision = 1, .frameId = 1},
                                          {1, 24}, std::nullopt, std::nullopt, nullptr);
    QVERIFY(frame);
    auto graphics = createDeviceDomain();
    QVERIFY(graphics);
    auto execution = graphics->acquireExecutionScope();
    QRhi& rhi = graphics->rhi();
    DecodedVideoSource source(frame, VideoTargetReadback::Enabled);
    source.setToneMappingSettings({.peakDetectionEnabled = false});
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Enabled);
    auto state = surfaceState(*graphics, source.contentRevision(), 80, {4, 4});
    state.description.color.targetMinimumLuminanceNits = 0;
    ColorPrimaries const p3{{.68f, .32f}, {.265f, .69f}, {.15f, .06f}, {.3127f, .329f}};
    auto const capture = [&](bool wide, QRhiReadbackResult& result) {
        state.description.color.targetPrimariesKnown = wide;
        state.description.color.targetPrimaries = wide ? p3 : ColorPrimaries{};
        QVERIFY(producer.needsRender(state));
        QCOMPARE(producer.ensureSurface(state), VideoOperationResult::Ready);
        QRhiCommandBuffer* commands = nullptr;
        QCOMPARE(rhi.beginOffscreenFrame(&commands), QRhi::FrameOpSuccess);
        auto const rendered = producer.render(*commands, state);
        if (rendered == VideoOperationResult::Ready) {
            auto* read = rhi.nextResourceUpdateBatch();
            read->readBackTexture(QRhiReadbackDescription(&producer.textureForComposition()), &result);
            commands->resourceUpdate(read);
        }
        auto const ended = rhi.endOffscreenFrame();
        if (ended == QRhi::FrameOpSuccess) {
            producer.submissionAccepted();
            producer.commitPendingRender();
        } else {
            producer.submissionAborted();
            producer.discardPendingRender();
        }
        QCOMPARE(rendered, VideoOperationResult::Ready);
        QCOMPARE(ended, QRhi::FrameOpSuccess);
        QVERIFY(!result.data.isEmpty());
        QCOMPARE(producer.inputImportCount(), 1U);
    };
    QRhiReadbackResult wide, narrow, restored;
    capture(true, wide);
    capture(false, narrow);
    capture(true, restored);
    QVERIFY(pixel(wide, 2, 2).red > 1.1f);
    QVERIFY(pixel(wide, 2, 2).green < 0.0f);
    QVERIFY(wide.data != narrow.data);
    QCOMPARE(restored.data, wide.data);
    QCOMPARE(source.currentFrame(), frame);
}

void FfmpegFirstFrameTest::unknownSdrBlackPreservesPqNearBlack() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This test requires a supported graphics domain");
#else
    constexpr std::array inputNits{0.0f, 0.01f, 0.05f, 0.1f, 0.5f, 1.0f, 5.0f};
    auto const freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(freeFrame)> source(av_frame_alloc(), freeFrame);
    QVERIFY(source);
    source->format = AV_PIX_FMT_GBRP16LE;
    source->width = static_cast<int>(inputNits.size());
    source->height = 2;
    source->color_primaries = AVCOL_PRI_BT2020;
    source->color_trc = AVCOL_TRC_SMPTE2084;
    source->colorspace = AVCOL_SPC_RGB;
    source->color_range = AVCOL_RANGE_JPEG;
    source->chroma_location = AVCHROMA_LOC_UNSPECIFIED;
    QVERIFY(av_frame_get_buffer(source.get(), 0) >= 0);
    QVERIFY(av_frame_make_writable(source.get()) >= 0);

    auto const pqCode = [](float nits) {
        return static_cast<std::uint16_t>(std::lround(65535.0f * pl_hdr_rescale(PL_HDR_NITS, PL_HDR_PQ, nits)));
    };
    for (int plane = 0; plane < 3; ++plane) {
        for (int y = 0; y < source->height; ++y) {
            auto* const row = reinterpret_cast<std::uint16_t*>(source->data[plane] + y * source->linesize[plane]);
            for (std::size_t x = 0; x < inputNits.size(); ++x) {
                row[x] = pqCode(inputNits[x]);
            }
        }
    }

    AVFrameSideData* const lightSideData =
        av_frame_new_side_data(source.get(), AV_FRAME_DATA_CONTENT_LIGHT_LEVEL, sizeof(AVContentLightMetadata));
    QVERIFY(lightSideData);
    std::memset(lightSideData->data, 0, lightSideData->size);
    auto* const light = reinterpret_cast<AVContentLightMetadata*>(lightSideData->data);
    light->MaxCLL = 1000;

    QString cloneError;
    std::shared_ptr<DecodedVideoFrame const> const frame =
        DecodedVideoFrame::clone(*source,
                                 {
                                     .playbackGeneration = 96,
                                     .decoderRevision = 1,
                                     .frameId = 1,
                                 },
                                 {1, 24}, std::nullopt, std::nullopt, &cloneError);
    QVERIFY2(frame, qPrintable(cloneError));

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
    DecodedFrameCapture const knownZero = captureDecodedFrame(*graphics, frame, PL_COLOR_SDR_WHITE, 1.0f, std::nullopt,
                                                              0.0f, std::nullopt, {}, true, false, 100);
    DecodedFrameCapture const unknown = captureDecodedFrame(*graphics, frame, PL_COLOR_SDR_WHITE, 1.0f, std::nullopt,
                                                            0.0f, std::nullopt, {}, false, false, 100);
    QVERIFY2(knownZero.isSuccess(), qPrintable(knownZero.error));
    QVERIFY2(unknown.isSuccess(), qPrintable(unknown.error));
    QVERIFY(knownZero.producer.colorPolicy.contains(QStringLiteral("BT.2446A EETF")));
    QVERIFY(unknown.producer.colorPolicy.contains(QStringLiteral("BT.2446A EETF")));
    QVERIFY(unknown.producer.colorPolicy.contains(QStringLiteral("MaxCLL 1000 nits")));

    constexpr std::array knownZeroExpected{0.0f, 0.00480f, 0.02253f, 0.04383f, 0.20252f, 0.38763f, 1.69323f};
    constexpr std::array unknownExpected{0.1f, 0.17368f, 0.26449f, 0.33837f, 0.70709f, 1.03957f, 2.88958f};
    for (std::size_t index = 0; index < inputNits.size(); ++index) {
        FloatPixel const knownZeroPixel = pixel(knownZero.readback, static_cast<int>(index), 0);
        FloatPixel const unknownPixel = pixel(unknown.readback, static_cast<int>(index), 0);
        float const knownZeroSurface = knownZeroExpected[index] / 100.0f;
        float const unknownSurface = (unknownExpected[index] - 0.1f) / 99.9f;
        compareNear(knownZeroPixel.red, knownZeroSurface, std::max(0.00005f, knownZeroSurface * 0.06f));
        compareNear(unknownPixel.red, unknownSurface, std::max(0.00015f, unknownSurface * 0.06f));
        compareNear(knownZeroPixel.green, knownZeroPixel.red, 0.0001f);
        compareNear(knownZeroPixel.blue, knownZeroPixel.red, 0.0001f);
        compareNear(unknownPixel.green, unknownPixel.red, 0.0001f);
        compareNear(unknownPixel.blue, unknownPixel.red, 0.0001f);
        QVERIFY2(
            index == 0 || unknownPixel.red > knownZeroPixel.red,
            qPrintable(
                QStringLiteral("Unknown SDR black did not lift %1-nit PQ above known zero").arg(inputNits[index])));
    }
    // Source zero is content black for every target, regardless of a real or
    // inferred physical floor. Brightening that floor in the video texture was
    // the gray-bars regression; changing the tone operator alone did not fix it.
    for (float headroom : {1.0f, std::nextafter(1.0f, 2.0f), 4.0f}) {
        for (std::optional<float> minimum :
             {std::optional<float>{}, std::optional<float>{0}, std::optional<float>{.2f}}) {
            for (int sourceWhite : {100, 203}) {
                auto const capture =
                    captureDecodedFrame(*graphics, frame, 80, headroom, std::nullopt, minimum.value_or(0), std::nullopt,
                                        {}, minimum.has_value(), false, sourceWhite);
                QVERIFY2(capture.isSuccess(), qPrintable(capture.error));
                auto const black = pixel(capture.readback, 0, 0);
                compareNear(black.red, 0, .00001f);
                compareNear(black.green, 0, .00001f);
                compareNear(black.blue, 0, .00001f);
                QVERIFY(pixel(capture.readback, 1, 0).red > black.red);
            }
        }
    }

    // Independent boundary oracle: libplacebo's complete sRGB output, with no
    // application normalization hook. Inverting its transfer must reproduce
    // the production linear working texture at the SDR endpoint.
    auto execution = graphics->acquireExecutionScope();
    auto const& context = graphics->libplaceboContext();
    pl_fmt const format =
        pl_find_fmt(context.gpu, PL_FMT_FLOAT, 4, 32, 32,
                    static_cast<pl_fmt_caps>(PL_FMT_CAP_SAMPLEABLE | PL_FMT_CAP_RENDERABLE | PL_FMT_CAP_HOST_READABLE));
    QVERIFY(format);
    std::array<std::array<float, 4>, inputNits.size() * 2> input{};
    for (std::size_t i = 0; i < input.size(); ++i) {
        float const encoded = pqCode(inputNits[i % inputNits.size()]) / 65535.0f;
        input[i] = {encoded, encoded, encoded, 1};
    }
    pl_tex_params inputParameters{};
    inputParameters.w = source->width;
    inputParameters.h = source->height;
    inputParameters.format = format;
    inputParameters.sampleable = true;
    inputParameters.initial_data = input.data();
    pl_tex inputTexture = pl_tex_create(context.gpu, &inputParameters);
    QVERIFY(inputTexture);
    auto inputCleanup = qScopeGuard([&] { pl_tex_destroy(context.gpu, &inputTexture); });
    pl_tex_params outputParameters = inputParameters;
    outputParameters.initial_data = nullptr;
    outputParameters.renderable = outputParameters.host_readable = true;
    pl_tex outputTexture = pl_tex_create(context.gpu, &outputParameters);
    QVERIFY(outputTexture);
    auto outputCleanup = qScopeGuard([&] { pl_tex_destroy(context.gpu, &outputTexture); });
    pl_renderer renderer = pl_renderer_create(context.log, context.gpu);
    QVERIFY(renderer);
    auto rendererCleanup = qScopeGuard([&] { pl_renderer_destroy(&renderer); });
    pl_frame inputFrame{};
    inputFrame.num_planes = 1;
    inputFrame.planes[0].texture = inputTexture;
    inputFrame.planes[0].components = 4;
    for (int i = 0; i < 4; ++i) {
        inputFrame.planes[0].component_mapping[i] = i;
    }
    inputFrame.repr = pl_color_repr_rgb;
    inputFrame.color.primaries = PL_COLOR_PRIM_BT_2020;
    inputFrame.color.transfer = PL_COLOR_TRC_PQ;
    inputFrame.color.hdr.max_luma = inputFrame.color.hdr.max_cll = 1000;
    pl_color_space_infer(&inputFrame.color);
    pl_frame outputFrame = inputFrame;
    outputFrame.planes[0].texture = outputTexture;
    outputFrame.color = pl_color_space_srgb;
    outputFrame.color.hdr.prim = *pl_raw_primaries_get(PL_COLOR_PRIM_BT_709);
    outputFrame.color.hdr.max_luma = 203;
    pl_color_map_params map = pl_color_map_default_params;
    map.tone_mapping_function = &pl_tone_map_bt2446a;
    map.inverse_tone_mapping = false;
    pl_render_params render = pl_render_default_params;
    render.color_map_params = &map;
    render.dither_params = nullptr;
    render.peak_detect_params = nullptr;
    for (std::optional<float> minimum : {std::optional<float>{}, std::optional<float>{0}, std::optional<float>{.2f}}) {
        outputFrame.color.hdr.min_luma = minimum ? std::max(*minimum, PL_COLOR_HDR_BLACK) : .203f;
        QVERIFY(pl_render_image(renderer, &inputFrame, &outputFrame, &render));
        std::array<std::array<float, 4>, inputNits.size() * 2> result{};
        pl_tex_transfer_params download{};
        download.tex = outputTexture;
        download.ptr = result.data();
        QVERIFY(pl_tex_download(context.gpu, &download));
        auto const capture = captureDecodedFrame(*graphics, frame, 203, 1, std::nullopt, minimum.value_or(0),
                                                 std::nullopt, {}, minimum.has_value(), false, 203);
        QVERIFY2(capture.isSuccess(), qPrintable(capture.error));
        for (std::size_t x = 0; x < inputNits.size(); ++x) {
            float const encoded = result[x][0];
            float const expected = encoded <= .04045f ? encoded / 12.92f : std::pow((encoded + .055f) / 1.055f, 2.4f);
            compareNear(pixel(capture.readback, int(x), 0).red, expected, .00008f);
        }
    }
    outputFrame.color.transfer = PL_COLOR_TRC_LINEAR;
    outputFrame.color.hdr.max_luma = 1000;
    outputFrame.color.hdr.min_luma = .2f;
    map.tone_mapping_function = &pl_tone_map_spline;
    QVERIFY(pl_render_image(renderer, &inputFrame, &outputFrame, &render));
    std::array<std::array<float, 4>, inputNits.size() * 2> absoluteOracle{};
    pl_tex_transfer_params absoluteDownload{};
    absoluteDownload.tex = outputTexture;
    absoluteDownload.ptr = absoluteOracle.data();
    QVERIFY(pl_tex_download(context.gpu, &absoluteDownload));
    // Absolute PQ retains physical target selection, then uses the same
    // black-relative coordinates before composition.
    for (int reference : {100, 203}) {
        auto const absolute = captureDecodedFrame(*graphics, frame, 250, 4, std::nullopt, .2f, 250.0f / 80, {}, true,
                                                  false, reference, true, true);
        QVERIFY2(absolute.isSuccess(), qPrintable(absolute.error));
        compareNear(pixel(absolute.readback, 0, 0).red, 0, .00001f);
        compareNear(pixel(absolute.compositionReadback, 0, 0).red, 0, .00001f);
        for (std::size_t x = 0; x < inputNits.size(); ++x) {
            float const expected = (203 * absoluteOracle[x][0] - .2f) / (250 - .2f);
            compareNear(pixel(absolute.readback, int(x), 0).red, expected, .00008f);
        }
    }

#endif
}

void FfmpegFirstFrameTest::dualFormatPreferenceRemapsPausedFrame_data() {
    QTest::addColumn<bool>("zeroAverage");
    QTest::newRow("authored-curve") << false;
    QTest::newRow("zero-average") << true;
}

void FfmpegFirstFrameTest::dualFormatPreferenceRemapsPausedFrame() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This test requires a supported graphics domain");
#else
    QFETCH(bool, zeroAverage);
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/dovi-profile81-hevc.hevc");
    FfmpegFirstFrameResult const decoded = decodeFirstVideoFrame(fixture, {
                                                                              .playbackGeneration = 46,
                                                                              .decoderRevision = 1,
                                                                              .frameId = 1,
                                                                          });
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));

    AVFrame* dualSource = av_frame_clone(&decoded.frame->ffmpegFrame());
    QVERIFY(dualSource);
    AVFrameSideData* dynamic =
        av_frame_new_side_data(dualSource, AV_FRAME_DATA_DYNAMIC_HDR_PLUS, sizeof(AVDynamicHDRPlus));
    QVERIFY(dynamic);
    std::memset(dynamic->data, 0, dynamic->size);
    auto* hdr10Plus = reinterpret_cast<AVDynamicHDRPlus*>(dynamic->data);
    hdr10Plus->itu_t_t35_country_code = 0xb5;
    hdr10Plus->application_version = 1;
    hdr10Plus->num_windows = 1;
    hdr10Plus->targeted_system_display_maximum_luminance = {600, 1};
    hdr10Plus->params[0].maxscl[0] = {32, 100};
    hdr10Plus->params[0].maxscl[1] = {30, 100};
    hdr10Plus->params[0].maxscl[2] = {28, 100};
    hdr10Plus->params[0].average_maxrgb = {zeroAverage ? 0 : 1, 10};
    hdr10Plus->params[0].tone_mapping_flag = 1;
    hdr10Plus->params[0].knee_point_x = {1, 2};
    hdr10Plus->params[0].knee_point_y = {1, 2};
    hdr10Plus->params[0].num_bezier_curve_anchors = 2;
    hdr10Plus->params[0].bezier_curve_anchors[0] = {2, 3};
    hdr10Plus->params[0].bezier_curve_anchors[1] = {5, 6};

    QString frameError;
    std::shared_ptr<DecodedVideoFrame const> const dualFrame = DecodedVideoFrame::clone(
        *dualSource, decoded.frame->identity(), decoded.frame->timing().timeBase, std::nullopt, true, &frameError);
    av_frame_free(&dualSource);
    QVERIFY2(dualFrame, qPrintable(frameError));
    QCOMPARE(dualFrame->dynamicRange(), VideoDynamicRange::DolbyVision);

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
    // The preference selects the whole metadata family, not just the curve.
    // Adding HDR10+ to the same Dolby picture must not change its exposure.
    auto const dolbyOnly = captureDecodedFrame(*graphics, decoded.frame);
    auto const preferDolby = captureDecodedFrame(*graphics, dualFrame);
    QVERIFY2(dolbyOnly.isSuccess(), qPrintable(dolbyOnly.error));
    QVERIFY2(preferDolby.isSuccess(), qPrintable(preferDolby.error));
    QVERIFY(preferDolby.input.metadataPath.contains(QStringLiteral("Dolby Vision reshape mapped")));
    QCOMPARE(preferDolby.readback.data, dolbyOnly.readback.data);

    if (zeroAverage) {
        for (float headroom : {1.0f, 6.0f}) {
            auto const captured = captureDecodedFrame(*graphics, dualFrame, 203.0f, headroom, std::nullopt, 0.0f,
                                                      std::nullopt, {}, true, true);
            QVERIFY2(captured.isSuccess(), qPrintable(captured.error));
            QVERIFY(captured.producer.colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")));
            verifyNeutralPatchProperties(neutralPatchPixels(captured.readback), headroom, 0.12f);
        }
    }
    GraphicsDeviceExecutionScope execution = graphics->acquireExecutionScope();
    DecodedVideoSource source(dualFrame, VideoTargetReadback::Disabled);
    source.setToneMappingSettings({.peakDetectionEnabled = false});
    QVERIFY(source.preferHdr10Plus());
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Disabled);
    QRhi& rhi = graphics->rhi();

    auto const render = [&](float headroom) {
        RenderedVideoSurfaceState state =
            surfaceState(*graphics, source.contentRevision(), 203.0f, dualFrame->geometry().visibleSize, headroom);
        if (producer.ensureSurface(state) != VideoOperationResult::Ready) {
            return false;
        }
        QRhiCommandBuffer* commandBuffer = nullptr;
        if (rhi.beginOffscreenFrame(&commandBuffer) != QRhi::FrameOpSuccess || !commandBuffer) {
            return false;
        }
        if (producer.render(*commandBuffer, state) != VideoOperationResult::Ready ||
            producer.prepareForComposition(*commandBuffer) != VideoOperationResult::Ready) {
            rhi.endOffscreenFrame(QRhi::SkipPresent);
            producer.submissionAborted();
            producer.discardPendingRender();
            return false;
        }
        if (rhi.endOffscreenFrame() != QRhi::FrameOpSuccess) {
            producer.submissionAborted();
            producer.discardPendingRender();
            return false;
        }
        producer.submissionAccepted();
        producer.commitPendingRender();
        return true;
    };

    QVERIFY(render(1.0f));
    QCOMPARE(producer.inputImportCount(), 1U);
    QVERIFY(producer.frameImportDiagnostics().metadataPath.contains(QStringLiteral("base-layer representation")));
    QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")));

    QVERIFY(render(6.0f));
    QCOMPARE(producer.inputImportCount(), 1U);
    for (float headroom : {1.1f, 1.01f, 1.001f, 1.0001f, 1.0f}) {
        QVERIFY(render(headroom));
        QCOMPARE(producer.inputImportCount(), 1U);
        QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")));
    }

    auto const revision = source.contentRevision();
    QSignalSpy updates(&source, &RenderedVideoSource::updateRequested);
    QVERIFY(source.preferHdr10Plus());
    source.setPreferHdr10Plus(false);
    QVERIFY(source.contentRevision() != revision);
    QCOMPARE(updates.count(), 1);
    auto state = surfaceState(*graphics, source.contentRevision(), 203.0f, dualFrame->geometry().visibleSize, 1.0f);
    QVERIFY(producer.needsRender(state));
    QVERIFY(render(1.0f));
    QVERIFY(!producer.needsRender(state));
    QCOMPARE(producer.inputImportCount(), 2U);
    QVERIFY(producer.frameImportDiagnostics().metadataPath.contains(QStringLiteral("Dolby Vision reshape mapped")));
    QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("BT.2446A EETF")));
    source.setPreferHdr10Plus(false);
    QCOMPARE(updates.count(), 1);
    QVERIFY(!producer.needsRender(state));

    source.setPreferHdr10Plus(true);
    QVERIFY(render(1.0f));
    QCOMPARE(producer.inputImportCount(), 3U);
    QVERIFY(producer.frameImportDiagnostics().metadataPath.contains(QStringLiteral("base-layer representation")));
    QVERIFY(producer.diagnostics().colorPolicy.contains(QStringLiteral("ST 2094-40 EETF")));
    QVERIFY(render(1.0f));
    QCOMPARE(producer.inputImportCount(), 3U);

#endif
}

void FfmpegFirstFrameTest::realDemuxDecodeImportAndComposition() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This test requires a supported graphics domain");
#else
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-rgb-first-frame.ppm");
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-rgb-first-frame.toml");
    QByteArray const declaredHash = expectedFixtureHash(manifest);
    QVERIFY2(!declaredHash.isEmpty(), "Fixture manifest has no valid SHA-256");
    QCOMPARE(fixtureHash(fixture), declaredHash);

    FfmpegFirstFrameResult const decoded = decodeFirstVideoFrame(fixture, {
                                                                              .playbackGeneration = 7,
                                                                              .decoderRevision = 11,
                                                                              .frameId = 1,
                                                                          });
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    FfmpegFirstFrameResult const secondDecode = decodeFirstVideoFrame(fixture, {
                                                                                   .playbackGeneration = 7,
                                                                                   .decoderRevision = 11,
                                                                                   .frameId = 2,
                                                                               });
    QVERIFY2(secondDecode.isSuccess(), qPrintable(secondDecode.error));
    QVERIFY(decoded.frame->identity() != secondDecode.frame->identity());
    bool const expectedImageDemuxer =
        decoded.diagnostics.containerFormat.contains(QStringLiteral("image"), Qt::CaseInsensitive) ||
        decoded.diagnostics.containerFormat.contains(QStringLiteral("ppm"), Qt::CaseInsensitive);
    QVERIFY2(
        expectedImageDemuxer,
        qPrintable(QStringLiteral("Unexpected FFmpeg image demuxer: %1").arg(decoded.diagnostics.containerFormat)));
    QCOMPARE(decoded.diagnostics.decoderName, QStringLiteral("ppm"));
    QCOMPARE(decoded.frame->identity().playbackGeneration, 7U);
    QCOMPARE(decoded.frame->identity().decoderRevision, 11U);
    QCOMPARE(decoded.frame->geometry().codedSize, QSize(4, 4));
    QCOMPARE(decoded.frame->storage().kind, VideoFrameStorageKind::SoftwarePlanes);
    QCOMPARE(decoded.frame->storage().softwareFormat, QStringLiteral("rgb24"));

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
    QRhi& rhi = graphics->rhi();
    DecodedVideoSource source(decoded.frame, VideoTargetReadback::Enabled);
    source.setFrame(secondDecode.frame);
    QCOMPARE(source.contentRevision(), 2U);
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Enabled);
    RenderedVideoSurfaceState state = surfaceState(*graphics, source.contentRevision());
    QCOMPARE(producer.ensureSurface(state), VideoOperationResult::Ready);

    std::unique_ptr<QRhiTexture> uiTexture(rhi.newTexture(QRhiTexture::RGBA8, {1, 1}, 1));
    QVERIFY(uiTexture->create());
    std::unique_ptr<QRhiTexture> subtitleTexture(rhi.newTexture(QRhiTexture::RGBA8, {1, 1}, 1));
    QVERIFY(subtitleTexture->create());
    std::unique_ptr<QRhiTexture> compositionTexture(
        rhi.newTexture(QRhiTexture::RGBA16F, {4, 4}, 1, QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    QVERIFY(compositionTexture->create());
    QRhiTextureRenderTargetDescription const compositionDescription(QRhiColorAttachment(compositionTexture.get()));
    std::unique_ptr<QRhiTextureRenderTarget> compositionTarget(rhi.newTextureRenderTarget(compositionDescription));
    std::unique_ptr<QRhiRenderPassDescriptor> compositionPass(compositionTarget->newCompatibleRenderPassDescriptor());
    compositionTarget->setRenderPassDescriptor(compositionPass.get());
    QVERIFY(compositionTarget->create());

    HdrCompositor compositor(rhi);
    QCOMPARE(
        compositor.initialize(*compositionPass, &producer.textureForComposition(), subtitleTexture.get(), *uiTexture),
        HdrCompositor::ResourceResult::Ready);

    auto const capture = [&](RenderedVideoSurfaceState const& requested, QRhiReadbackResult& surfaceReadback,
                             QRhiReadbackResult& compositionReadback) {
        QRhiCommandBuffer* commandBuffer = nullptr;
        if (rhi.beginOffscreenFrame(&commandBuffer) != QRhi::FrameOpSuccess || !commandBuffer) {
            return false;
        }

        QByteArray const transparentUi(4, '\0');
        QRhiResourceUpdateBatch* updates = rhi.nextResourceUpdateBatch();
        updates->uploadTexture(uiTexture.get(), QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                                    0, 0, QRhiTextureSubresourceUploadDescription(transparentUi))));
        updates->uploadTexture(subtitleTexture.get(),
                               QRhiTextureUploadDescription(QRhiTextureUploadEntry(
                                   0, 0, QRhiTextureSubresourceUploadDescription(transparentUi))));
        commandBuffer->resourceUpdate(updates);

        if (producer.render(*commandBuffer, requested) != VideoOperationResult::Ready ||
            producer.prepareForComposition(*commandBuffer) != VideoOperationResult::Ready) {
            rhi.endOffscreenFrame(QRhi::SkipPresent);
            producer.submissionAborted();
            producer.discardPendingRender();
            return false;
        }

        HdrCompositorParameters parameters;
        parameters.viewportSize = {4.0f, 4.0f};
        parameters.videoOrigin = {0.0f, 0.0f};
        parameters.videoSize = {4.0f, 4.0f};
        parameters.sdrScale = 1.0f;
        parameters.ndcYUp = rhi.isYUpInNDC() ? 1.0f : 0.0f;
        parameters.outputEncoding = 2.0f;
        compositor.render(*commandBuffer, *compositionTarget, {4, 4}, parameters);

        bool surfaceCompleted = false;
        bool compositionCompleted = false;
        surfaceReadback.completed = [&surfaceCompleted] { surfaceCompleted = true; };
        compositionReadback.completed = [&compositionCompleted] { compositionCompleted = true; };
        updates = rhi.nextResourceUpdateBatch();
        updates->readBackTexture(QRhiReadbackDescription(&producer.textureForComposition()), &surfaceReadback);
        updates->readBackTexture(QRhiReadbackDescription(compositionTexture.get()), &compositionReadback);
        commandBuffer->resourceUpdate(updates);

        QRhi::FrameOpResult const frameResult = rhi.endOffscreenFrame();
        if (frameResult == QRhi::FrameOpSuccess) {
            producer.submissionAccepted();
            producer.commitPendingRender();
        } else {
            producer.submissionAborted();
            producer.discardPendingRender();
        }
        return frameResult == QRhi::FrameOpSuccess && surfaceCompleted && compositionCompleted;
    };

    QRhiReadbackResult surfaceReadback;
    QRhiReadbackResult compositionReadback;
    QVERIFY(capture(state, surfaceReadback, compositionReadback));
    QCOMPARE(surfaceReadback.format, QRhiTexture::RGBA16F);
    QCOMPARE(surfaceReadback.pixelSize, QSize(4, 4));
    QCOMPARE(producer.inputImportCount(), 1U);

    FloatPixel const red = pixel(surfaceReadback, 0, 0);
    QVERIFY(red.red > 0.95f);
    QVERIFY(red.green < 0.02f);
    QVERIFY(red.blue < 0.02f);
    compareNear(red.alpha, 1.0f, 0.002f);
    FloatPixel const green = pixel(surfaceReadback, 1, 0);
    QVERIFY(green.red < 0.02f);
    QVERIFY(green.green > 0.95f);
    QVERIFY(green.blue < 0.02f);
    FloatPixel const gray = pixel(surfaceReadback, 1, 1);
    QVERIFY(gray.red > 0.15f && gray.red < 0.30f);
    compareNear(gray.red, gray.green, 0.01f);
    compareNear(gray.green, gray.blue, 0.01f);

    FloatPixel const composed = pixel(compositionReadback, 0, 0);
    compareNear(composed.red, red.red, 0.01f);
    compareNear(composed.green, red.green, 0.01f);
    compareNear(composed.blue, red.blue, 0.01f);

    VideoFrameImportDiagnostics const& input = producer.frameImportDiagnostics();
    QVERIFY(input.isValid());
    QCOMPARE(input.path, VideoFrameImportPath::SoftwareUpload);
    QCOMPARE(input.knownCpuDownloadsPerFrame, 0U);
    QCOMPARE(input.knownCpuUploadsPerFrame, 1U);
    QCOMPARE(input.knownGpuCopiesPerFrame, 0U);
    RenderedVideoProducerDiagnostics const diagnostics = producer.diagnostics();
    QVERIFY(diagnostics.isValid());
    QCOMPARE(diagnostics.target.outputPath, VideoOutputPath::DirectRenderTarget);
    QCOMPARE(diagnostics.target.knownOutputGpuCopiesPerRender, 0U);
    QCOMPARE(diagnostics.target.knownOutputCpuTransfersPerRender, 0U);

    RenderedVideoSurfaceState changedTarget = state;
    changedTarget.description.color.referenceWhiteNits = 100.0f;
    QCOMPARE(producer.ensureSurface(changedTarget), VideoOperationResult::Ready);
    QVERIFY(producer.needsRender(changedTarget));
    QRhiReadbackResult changedSurface;
    QRhiReadbackResult changedComposition;
    QVERIFY(capture(changedTarget, changedSurface, changedComposition));
    QCOMPARE(producer.inputImportCount(), 1U);
    FloatPixel const changedRed = pixel(changedSurface, 0, 0);
    compareNear(changedRed.red, red.red, 0.02f);
    compareNear(changedRed.green, red.green, 0.02f);
    compareNear(changedRed.blue, red.blue, 0.02f);
#endif
}

void FfmpegFirstFrameTest::compressedYuvMetadataAndRendering() {
#if !defined(Q_OS_WIN) && !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This test requires a supported graphics domain");
#else
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-ffv1.mkv");
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-ffv1.toml");
    QByteArray const declaredHash = expectedFixtureHash(manifest);
    QVERIFY2(!declaredHash.isEmpty(), "Fixture manifest has no valid SHA-256");
    QCOMPARE(fixtureHash(fixture), declaredHash);

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
    FfmpegFirstFrameResult const decoded = decodeFirstVideoFrame(fixture,
                                                                 {
                                                                     .playbackGeneration = 13,
                                                                     .decoderRevision = 1,
                                                                     .frameId = 1,
                                                                 },
                                                                 graphics->videoDecodeCapability());
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    QVERIFY(decoded.diagnostics.containerFormat.contains(QStringLiteral("matroska")));
    QCOMPARE(decoded.diagnostics.decoderName, QStringLiteral("ffv1"));
    QVERIFY(!decoded.diagnostics.hardwareAccelerated);
    QCOMPARE(decoded.diagnostics.decodePath, QStringLiteral("Software"));
    QVERIFY2(!decoded.diagnostics.hardwareFallbackReason.isEmpty(),
             "Software fallback must explain why hardware was unavailable");

    DecodedVideoFrame const& frame = *decoded.frame;
    QCOMPARE(frame.geometry().codedSize, QSize(96, 64));
    QCOMPARE(frame.geometry().visibleSize, QSize(96, 64));
    QVERIFY(frame.geometry().sampleAspectRatioKnown);
    QCOMPARE(frame.geometry().sampleAspectRatio.numerator, 32);
    QCOMPARE(frame.geometry().sampleAspectRatio.denominator, 27);
    QCOMPARE(frame.storage().kind, VideoFrameStorageKind::SoftwarePlanes);
    QCOMPARE(frame.storage().softwareFormat, QStringLiteral("yuv420p"));
    QCOMPARE(frame.signal().componentDepth, 8);
    QCOMPARE(frame.signal().colorPrimaries, QStringLiteral("bt709"));
    QCOMPARE(frame.signal().transferFunction, QStringLiteral("bt709"));
    QCOMPARE(frame.signal().matrixCoefficients, QStringLiteral("bt709"));
    QCOMPARE(frame.signal().colorRange, QStringLiteral("tv"));
    QCOMPARE(frame.signal().chromaLocation, QStringLiteral("left"));
    QVERIFY(frame.timing().pts);
    QCOMPARE(*frame.timing().pts, 0);
    QVERIFY(frame.timing().duration);
    QCOMPARE(*frame.timing().duration, 250);
    QCOMPARE(frame.timing().timeBase.numerator, 1);
    QCOMPARE(frame.timing().timeBase.denominator, 1000);

    struct YuvSample {
        int x;
        int y;
        std::uint8_t luma;
        std::uint8_t chromaBlue;
        std::uint8_t chromaRed;
    };
    constexpr std::array samples{
        YuvSample{16, 16, 16, 128, 128}, YuvSample{48, 16, 126, 128, 128}, YuvSample{80, 16, 235, 128, 128},
        YuvSample{16, 48, 63, 102, 240}, YuvSample{48, 48, 173, 42, 26},   YuvSample{80, 48, 32, 240, 118},
    };
    AVFrame const& avFrame = frame.ffmpegFrame();
    for (YuvSample const& sample : samples) {
        QCOMPARE(avFrame.data[0][sample.y * avFrame.linesize[0] + sample.x], sample.luma);
        QCOMPARE(avFrame.data[1][(sample.y / 2) * avFrame.linesize[1] + sample.x / 2], sample.chromaBlue);
        QCOMPARE(avFrame.data[2][(sample.y / 2) * avFrame.linesize[2] + sample.x / 2], sample.chromaRed);
    }

    QRhi& rhi = graphics->rhi();
    DecodedVideoSource source(decoded.frame, VideoTargetReadback::Enabled);
    source.setToneMappingSettings({.peakDetectionEnabled = false});
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Enabled);
    RenderedVideoSurfaceState const state = surfaceState(*graphics, source.contentRevision(), 203.0f, {96, 64});
    QCOMPARE(producer.ensureSurface(state), VideoOperationResult::Ready);

    QRhiCommandBuffer* commandBuffer = nullptr;
    QCOMPARE(rhi.beginOffscreenFrame(&commandBuffer), QRhi::FrameOpSuccess);
    QVERIFY(commandBuffer);
    QCOMPARE(producer.render(*commandBuffer, state), VideoOperationResult::Ready);
    QCOMPARE(producer.prepareForComposition(*commandBuffer), VideoOperationResult::Ready);

    QRhiReadbackResult readback;
    bool readbackCompleted = false;
    readback.completed = [&readbackCompleted] { readbackCompleted = true; };
    QRhiResourceUpdateBatch* updates = rhi.nextResourceUpdateBatch();
    updates->readBackTexture(QRhiReadbackDescription(&producer.textureForComposition()), &readback);
    commandBuffer->resourceUpdate(updates);
    QRhi::FrameOpResult const frameResult = rhi.endOffscreenFrame();
    if (frameResult == QRhi::FrameOpSuccess) {
        producer.submissionAccepted();
        producer.commitPendingRender();
    } else {
        producer.submissionAborted();
        producer.discardPendingRender();
    }
    QCOMPARE(frameResult, QRhi::FrameOpSuccess);
    QVERIFY(readbackCompleted);
    QCOMPARE(readback.format, QRhiTexture::RGBA16F);
    QCOMPARE(readback.pixelSize, QSize(96, 64));
    QVERIFY(readback.data.size() >=
            readback.pixelSize.width() * readback.pixelSize.height() * 4 * qsizetype(sizeof(qfloat16)));

    struct ExpectedRgb {
        int x;
        int y;
        float red;
        float green;
        float blue;
    };
    constexpr std::array expected{
        ExpectedRgb{16, 16, 0.0f, 0.0f, 0.0f},     ExpectedRgb{48, 16, 0.19165f, 0.19165f, 0.19165f},
        ExpectedRgb{80, 16, 1.0f, 1.0f, 1.0f},     ExpectedRgb{16, 48, 1.0f, 0.00051f, 0.0f},
        ExpectedRgb{48, 48, 0.0f, 1.0f, 0.00099f}, ExpectedRgb{80, 48, 0.00061f, 0.00007f, 1.0f},
    };
    for (ExpectedRgb const& sample : expected) {
        FloatPixel const actual = pixel(readback, sample.x, sample.y);
        compareNear(actual.red, sample.red, 0.02f);
        compareNear(actual.green, sample.green, 0.02f);
        compareNear(actual.blue, sample.blue, 0.02f);
        compareNear(actual.alpha, 1.0f, 0.002f);
    }
    QCOMPARE(producer.inputImportCount(), 1U);
    QCOMPARE(producer.frameImportDiagnostics().path, VideoFrameImportPath::SoftwareUpload);
#endif
}

void FfmpegFirstFrameTest::continuousDecodeDrainsEveryFrame() {
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-ffv1.mkv");
    std::vector<std::shared_ptr<DecodedVideoFrame const>> frames;
    FfmpegVideoDecodeResult const result = decodeVideoFrames(
        {
            .input = fixture,
            .firstFrameIdentity =
                {
                    .playbackGeneration = 17,
                    .decoderRevision = 3,
                    .frameId = 40,
                },
        },
        [&frames](std::shared_ptr<DecodedVideoFrame const> frame, FfmpegVideoStreamDiagnostics const&) {
            frames.push_back(std::move(frame));
            return true;
        });

    QVERIFY2(result.isSuccess(), qPrintable(result.error));
    QVERIFY(result.endOfStream);
    QVERIFY(!result.stopped);
    QCOMPARE(result.framesDecoded, 3U);
    QCOMPARE(frames.size(), 3U);
    QCOMPARE(frames[0]->identity().frameId, 40U);
    QCOMPARE(frames[1]->identity().frameId, 41U);
    QCOMPARE(frames[2]->identity().frameId, 42U);
    QCOMPARE(frames[0]->timing().ptsMicroseconds(), std::optional<std::int64_t>(0));
    QCOMPARE(frames[1]->timing().ptsMicroseconds(), std::optional<std::int64_t>(250'000));
    QCOMPARE(frames[2]->timing().ptsMicroseconds(), std::optional<std::int64_t>(500'000));
    QCOMPARE(result.diagnostics.nominalFrameDurationMicroseconds, std::optional<std::int64_t>(250'000));
}

void FfmpegFirstFrameTest::seekDecodesInterFramePreroll() {
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264-seek.mkv");
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264-seek.toml");
    QByteArray const declaredHash = expectedFixtureHash(manifest);
    QVERIFY2(!declaredHash.isEmpty(), "Fixture manifest has no valid SHA-256");
    QCOMPARE(fixtureHash(fixture), declaredHash);

    FfmpegFirstFrameResult const initial = decodeFirstVideoFrame(fixture, {
                                                                              .playbackGeneration = 18,
                                                                              .decoderRevision = 1,
                                                                              .frameId = 1,
                                                                          });
    QVERIFY2(initial.isSuccess(), qPrintable(initial.error));
    QVERIFY(initial.diagnostics.seekable);
    QVERIFY(initial.diagnostics.timelineOrigin);

    std::vector<std::int64_t> decodedPts;
    std::optional<VideoSignalDescription> decodedSignal;
    FfmpegVideoDecodeResult const sought = decodeVideoFrames(
        {
            .input = fixture,
            .firstFrameIdentity =
                {
                    .playbackGeneration = 19,
                    .decoderRevision = 1,
                    .frameId = 1,
                },
            .start =
                {
                    .targetPositionMicroseconds = 3'250'000,
                    .timelineOrigin = initial.diagnostics.timelineOrigin,
                    .performDemuxSeek = true,
                },
        },
        [&decodedPts, &decodedSignal](std::shared_ptr<DecodedVideoFrame const> frame,
                                      FfmpegVideoStreamDiagnostics const&) {
            auto const pts = frame->timing().ptsMicroseconds();
            if (!pts) {
                return false;
            }
            if (!decodedSignal) {
                decodedSignal = frame->signal();
            }
            decodedPts.push_back(*pts);
            return *pts < 3'250'000;
        });

    QVERIFY2(sought.isSuccess(), qPrintable(sought.error));
    QVERIFY(sought.stopped);
    QCOMPARE(decodedPts.size(), 6U);
    QCOMPARE(decodedPts.front(), 2'000'000);
    QCOMPARE(decodedPts.back(), 3'250'000);
    QVERIFY(std::is_sorted(decodedPts.cbegin(), decodedPts.cend()));
    QVERIFY(decodedPts.front() < 3'250'000);
    QVERIFY(decodedSignal);
    QCOMPARE(decodedSignal->colorPrimaries, QStringLiteral("bt709"));
    QCOMPARE(decodedSignal->transferFunction, QStringLiteral("bt709"));
    QCOMPARE(decodedSignal->matrixCoefficients, QStringLiteral("bt709"));
}

void FfmpegFirstFrameTest::longTimelineSeekUses64BitTarget() {
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-ffv1-long-timeline.mkv");
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-ffv1-long-timeline.toml");
    QByteArray const declaredHash = expectedFixtureHash(manifest);
    QVERIFY2(!declaredHash.isEmpty(), "Fixture manifest has no valid SHA-256");
    QCOMPARE(fixtureHash(fixture), declaredHash);

    FfmpegFirstFrameResult const initial = decodeFirstVideoFrame(fixture, {
                                                                              .playbackGeneration = 20,
                                                                              .decoderRevision = 1,
                                                                              .frameId = 1,
                                                                          });
    QVERIFY2(initial.isSuccess(), qPrintable(initial.error));
    QVERIFY(initial.diagnostics.seekable);
    QVERIFY(initial.diagnostics.timelineOrigin);
    QCOMPARE(initial.diagnostics.durationMicroseconds, std::optional<std::int64_t>(3'001'000'000LL));

    std::optional<std::int64_t> firstSoughtPts;
    FfmpegVideoDecodeResult const sought = decodeVideoFrames(
        {
            .input = fixture,
            .firstFrameIdentity =
                {
                    .playbackGeneration = 21,
                    .decoderRevision = 1,
                    .frameId = 1,
                },
            .start =
                {
                    .targetPositionMicroseconds = 3'000'000'000LL,
                    .timelineOrigin = initial.diagnostics.timelineOrigin,
                    .performDemuxSeek = true,
                },
        },
        [&firstSoughtPts](std::shared_ptr<DecodedVideoFrame const> frame, FfmpegVideoStreamDiagnostics const&) {
            firstSoughtPts = frame->timing().ptsMicroseconds();
            return false;
        });

    QVERIFY2(sought.isSuccess(), qPrintable(sought.error));
    QVERIFY(sought.stopped);
    QCOMPARE(sought.framesDecoded, 1U);
    QCOMPARE(firstSoughtPts, std::optional<std::int64_t>(3'000'000'000LL));
}

void FfmpegFirstFrameTest::hardwareDecodeFailureRetriesSoftware() {
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-ffv1.mkv");
    VideoFrameIdentity const identity{
        .playbackGeneration = 19,
        .decoderRevision = 1,
        .frameId = 1,
    };
    int attempts = 0;
    bool receivedSoftwareFallback = false;
    FfmpegVideoDecodeResult const result = decodeVideoFramesWithFallback(
        {
            .device = {},
            .unavailableReason = {},
        },
        [&](VideoHardwareDecodeCapability const& capability, bool& hardwareSelected) {
            ++attempts;
            if (attempts == 1) {
                hardwareSelected = true;
                FfmpegVideoDecodeResult failure;
                failure.error = QStringLiteral("Injected post-selection hardware failure");
                return failure;
            }
            hardwareSelected = false;
            receivedSoftwareFallback =
                !capability.isAvailable() &&
                capability.unavailableReason.contains(QStringLiteral("Injected post-selection hardware failure"));
            return decodeVideoFrames(
                {
                    .input = fixture,
                    .firstFrameIdentity = identity,
                    .hardwareDecode = capability,
                    .extraHardwareFrames = 2,
                },
                [](std::shared_ptr<DecodedVideoFrame const>, FfmpegVideoStreamDiagnostics const&) { return false; });
        });

    QCOMPARE(attempts, 2);
    QVERIFY(receivedSoftwareFallback);
    QVERIFY2(result.isSuccess(), qPrintable(result.error));
    QVERIFY(!result.diagnostics.hardwareAccelerated);
    QCOMPARE(result.diagnostics.decodePath, QStringLiteral("Software"));
    QVERIFY(
        result.diagnostics.hardwareFallbackReason.contains(QStringLiteral("Injected post-selection hardware failure")));
}

void FfmpegFirstFrameTest::nativeHardwareDecodeDirectImport_data() {
    QTest::addColumn<QString>("fixtureName");
    QTest::addColumn<QString>("softwareFormat");
    QTest::addColumn<int>("componentDepth");
    QTest::addColumn<float>("comparisonTolerance");

    QTest::newRow("nv12-h264") << QStringLiteral("sdr-bt709-h264.mkv") << QStringLiteral("nv12") << 8 << 0.035f;
    QTest::newRow("p010-hevc") << QStringLiteral("hdr10-pq-hevc.hevc") << QStringLiteral("p010le") << 10 << 0.04f;
}

void FfmpegFirstFrameTest::nativeHardwareDecodeDirectImport() {
#if !defined(Q_OS_MACOS) && !defined(Q_OS_LINUX)
    QSKIP("This direct importer test requires VideoToolbox or VAAPI");
#else
    QFETCH(QString, fixtureName);
    QFETCH(QString, softwareFormat);
    QFETCH(int, componentDepth);
    QFETCH(float, comparisonTolerance);

    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/%1").arg(fixtureName);
    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the graphics domain");
#ifdef Q_OS_LINUX
    QCOMPARE(graphics->backend(), GraphicsBackend::Vulkan);
    constexpr auto requireVariable = "SUNPLAYER_REQUIRE_VAAPI";
    auto const apiName = QStringLiteral("VAAPI");
    auto const storageKind = VideoFrameStorageKind::VaapiSurface;
#else
    QCOMPARE(graphics->backend(), GraphicsBackend::Metal);
    constexpr auto requireVariable = "SUNPLAYER_REQUIRE_VIDEOTOOLBOX";
    auto const apiName = QStringLiteral("VideoToolbox");
    auto const storageKind = VideoFrameStorageKind::VideoToolboxSurface;
#endif

    VideoHardwareDecodeCapability const& hardwareDecode = graphics->videoDecodeCapability();
    if (!hardwareDecode.isAvailable()) {
        QString const reason = QStringLiteral("%1 unavailable: %2").arg(apiName, hardwareDecode.unavailableReason);
        if (qEnvironmentVariableIntValue(requireVariable) != 0) {
            QFAIL(qPrintable(reason));
        }
        QSKIP(qPrintable(reason));
    }

    FfmpegFirstFrameResult const hardware = decodeFirstVideoFrame(fixture,
                                                                  {
                                                                      .playbackGeneration = 51,
                                                                      .decoderRevision = 1,
                                                                      .frameId = 1,
                                                                  },
                                                                  hardwareDecode);
    QVERIFY2(hardware.isSuccess(), qPrintable(hardware.error));
    if (!hardware.diagnostics.hardwareAccelerated && !qEnvironmentVariableIntValue(requireVariable)) {
        QVERIFY(!hardware.diagnostics.hardwareFallbackReason.isEmpty());
        QSKIP(qPrintable(hardware.diagnostics.hardwareFallbackReason));
    }
    QVERIFY2(hardware.diagnostics.hardwareAccelerated, qPrintable(hardware.diagnostics.hardwareFallbackReason));
    QCOMPARE(hardware.diagnostics.decodePath, apiName);
    QVERIFY(hardware.diagnostics.hardwareFallbackReason.isEmpty());
    QCOMPARE(hardware.frame->storage().kind, storageKind);
    QCOMPARE(hardware.frame->storage().softwareFormat, softwareFormat);
    QCOMPARE(hardware.frame->storage().graphicsDeviceGeneration, std::optional<std::uint64_t>(graphics->generation()));
    QCOMPARE(hardware.frame->signal().componentDepth, componentDepth);

    FfmpegFirstFrameResult const software = decodeFirstVideoFrame(fixture, {
                                                                               .playbackGeneration = 52,
                                                                               .decoderRevision = 1,
                                                                               .frameId = 1,
                                                                           });
    QVERIFY2(software.isSuccess(), qPrintable(software.error));
    QVERIFY(!software.diagnostics.hardwareAccelerated);

    DecodedFrameCapture const hardwareCapture = captureDecodedFrame(*graphics, hardware.frame);
    QVERIFY2(hardwareCapture.isSuccess(), qPrintable(hardwareCapture.error));
    DecodedFrameCapture const softwareCapture = captureDecodedFrame(*graphics, software.frame);
    QVERIFY2(softwareCapture.isSuccess(), qPrintable(softwareCapture.error));

    QCOMPARE(hardwareCapture.input.path, VideoFrameImportPath::DirectHardwareSurface);
    QCOMPARE(hardwareCapture.input.knownCpuDownloadsPerFrame, 0U);
    QCOMPARE(hardwareCapture.input.knownCpuUploadsPerFrame, 0U);
    QCOMPARE(hardwareCapture.input.knownGpuCopiesPerFrame, 0U);
    QVERIFY(hardwareCapture.input.nativeResource.contains(softwareFormat.toUpper()));
#ifdef Q_OS_LINUX
    QVERIFY(hardwareCapture.input.nativeResource.contains(QStringLiteral("modifier=")));
    QVERIFY(hardwareCapture.input.synchronizationMode.contains(QStringLiteral("GPU-completion")));
    auto replacement = createDeviceDomain();
    QVERIFY(replacement);
    auto const stale = captureDecodedFrame(*replacement, hardware.frame);
    QVERIFY(!stale.isSuccess());
    QCOMPARE(stale.producer.failureKind, VideoFailureKind::HardwareFrameImportUnavailable);
    QVERIFY(stale.error.contains(QStringLiteral("stale graphics-device generation")));

    // Force an unavailable native importer through the real shared boundary.
    LibplaceboFrameImporter unavailable(graphics->libplaceboContext().gpu, graphics->generation(), {});
    QString importError;
    QVERIFY(!unavailable.map(*hardware.frame, false, &importError));
    QCOMPARE(unavailable.lastDiagnostics().failure, VideoFrameImportFailure::NativeHardwareImportUnavailable);
    QVERIFY(!importError.isEmpty());
#else
    QVERIFY(hardwareCapture.input.synchronizationMode.contains(QStringLiteral("CVPixelBuffer")));
#endif
    QCOMPARE(hardwareCapture.producer.target.outputPath, VideoOutputPath::DirectRenderTarget);
    QCOMPARE(hardwareCapture.producer.target.knownOutputGpuCopiesPerRender, 0U);
    QCOMPARE(hardwareCapture.producer.target.knownOutputCpuTransfersPerRender, 0U);
    QCOMPARE(hardwareCapture.readback.pixelSize, softwareCapture.readback.pixelSize);

    int const width = hardwareCapture.readback.pixelSize.width();
    int const height = hardwareCapture.readback.pixelSize.height();
    std::array const samplePoints{
        QPoint{width / 6, height / 4},     QPoint{width / 2, height / 4},     QPoint{width * 5 / 6, height / 4},
        QPoint{width / 6, height * 3 / 4}, QPoint{width / 2, height * 3 / 4}, QPoint{width * 5 / 6, height * 3 / 4},
    };
    for (QPoint const& sample : samplePoints) {
        FloatPixel const hardwarePixel = pixel(hardwareCapture.readback, sample.x(), sample.y());
        FloatPixel const softwarePixel = pixel(softwareCapture.readback, sample.x(), sample.y());
        compareNear(hardwarePixel.red, softwarePixel.red, comparisonTolerance);
        compareNear(hardwarePixel.green, softwarePixel.green, comparisonTolerance);
        compareNear(hardwarePixel.blue, softwarePixel.blue, comparisonTolerance);
        compareNear(hardwarePixel.alpha, 1.0f, 0.002f);
    }
#endif
}

void FfmpegFirstFrameTest::metalTargetResizesBeforeFirstSubmission() {
#ifndef Q_OS_MACOS
    QSKIP("The deferred Metal handoff is macOS-specific");
#else
    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the Metal graphics domain");
    GraphicsDeviceExecutionScope execution = graphics->acquireExecutionScope();
    std::unique_ptr<VideoTargetInterop> target = graphics->createVideoTarget({
        .producerApi = VideoProducerApi::Libplacebo,
        .readback = VideoTargetReadback::Disabled,
    });
    QVERIFY(target);

    RenderedVideoSurfaceDescription const initial = surfaceState(*graphics, 1, 203.0f, {8, 8}).description;
    RenderedVideoSurfaceDescription const resized = surfaceState(*graphics, 2, 203.0f, {12, 10}).description;
    QCOMPARE(target->ensureTarget(initial), VideoTargetUpdate::Created);
    QCOMPARE(target->ensureTarget(resized), VideoTargetUpdate::Resized);

    QRhi& rhi = graphics->rhi();
    QRhiCommandBuffer* commandBuffer = nullptr;
    QCOMPARE(rhi.beginOffscreenFrame(&commandBuffer), QRhi::FrameOpSuccess);
    QVERIFY(commandBuffer);
    QCOMPARE(target->prepareForComposition(*commandBuffer), VideoOperationResult::Ready);
    QRhi::FrameOpResult const result = rhi.endOffscreenFrame();
    if (result == QRhi::FrameOpSuccess) {
        target->submissionAccepted();
    } else {
        target->submissionAborted();
    }
    QCOMPARE(result, QRhi::FrameOpSuccess);
#endif
}

void FfmpegFirstFrameTest::continuousVaapiDecodeAndImport() {
#ifndef Q_OS_LINUX
    QSKIP("VAAPI decoding is Linux-specific");
#else
    auto graphics = createDeviceDomain();
    QVERIFY(graphics);
    auto const& capability = graphics->videoDecodeCapability();
    if (!capability.isAvailable()) {
        QVERIFY(!capability.unavailableReason.isEmpty());
        // Exercise actual decode/render with the unavailable capability first.
        auto software =
            decodeFirstVideoFrame(QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264.mkv"),
                                  {.playbackGeneration = 70, .decoderRevision = 1, .frameId = 1}, capability);
        QVERIFY2(software.isSuccess(), qPrintable(software.error));
        QVERIFY(!software.diagnostics.hardwareAccelerated);
        QCOMPARE(software.diagnostics.hardwareFallbackReason, capability.unavailableReason);
        auto capture = captureDecodedFrame(*graphics, software.frame);
        QVERIFY2(capture.isSuccess(), qPrintable(capture.error));
        QCOMPARE(capture.input.path, VideoFrameImportPath::SoftwareUpload);
        if (qEnvironmentVariableIntValue("SUNPLAYER_REQUIRE_VAAPI")) {
            QFAIL(qPrintable(capability.unavailableReason));
        }
        QSKIP(qPrintable(capability.unavailableReason));
    }

    auto execution = graphics->acquireExecutionScope();
    DecodedVideoSource source({}, VideoTargetReadback::Disabled);
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Disabled);
    QRhi& rhi = graphics->rhi();
    std::uint64_t rendered = 0;
    QString renderError;
    std::optional<std::int64_t> firstRenderedPts;
    auto const consume = [&](std::shared_ptr<DecodedVideoFrame const> frame,
                             FfmpegVideoStreamDiagnostics const& diagnostics) {
        if (!diagnostics.hardwareAccelerated || frame->storage().kind != VideoFrameStorageKind::VaapiSurface) {
            renderError = QStringLiteral("VAAPI decoding unexpectedly fell back to software");
            return false;
        }
        if (!firstRenderedPts) {
            firstRenderedPts = frame->timing().ptsMicroseconds();
        }
        source.setFrame(std::move(frame));
        auto const state =
            surfaceState(*graphics, source.contentRevision(), 203.0f, source.currentFrame()->geometry().visibleSize);
        if (producer.ensureSurface(state) != VideoOperationResult::Ready) {
            renderError = QStringLiteral("Could not provision the VAAPI render target");
            return false;
        }
        QRhiCommandBuffer* commands = nullptr;
        if (rhi.beginOffscreenFrame(&commands) != QRhi::FrameOpSuccess) {
            renderError = QStringLiteral("Could not begin VAAPI render");
            return false;
        }
        if (producer.render(*commands, state) != VideoOperationResult::Ready ||
            producer.prepareForComposition(*commands) != VideoOperationResult::Ready) {
            rhi.endOffscreenFrame(QRhi::SkipPresent);
            producer.submissionAborted();
            producer.discardPendingRender();
            renderError = producer.frameImportDiagnostics().fallbackReason;
            if (renderError.isEmpty()) {
                renderError = QStringLiteral("VAAPI render failed");
            }
            return false;
        }
        if (rhi.endOffscreenFrame() != QRhi::FrameOpSuccess) {
            producer.submissionAborted();
            producer.discardPendingRender();
            renderError = QStringLiteral("Could not submit VAAPI render");
            return false;
        }
        producer.submissionAccepted();
        producer.commitPendingRender();
        ++rendered;
        return true;
    };
    auto const request = FfmpegVideoDecodeRequest{
        .input = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264-seek.mkv"),
        .firstFrameIdentity = {.playbackGeneration = 71, .decoderRevision = 1, .frameId = 1},
        .hardwareDecode = capability,
        .extraHardwareFrames = static_cast<int>(VideoFrameQueue::capacity + 2),
    };
    auto const decoded = decodeVideoFrames(request, consume);
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    if (!decoded.diagnostics.hardwareAccelerated && rendered == 0 &&
        !qEnvironmentVariableIntValue("SUNPLAYER_REQUIRE_VAAPI")) {
        QVERIFY(!decoded.diagnostics.hardwareFallbackReason.isEmpty());
        QSKIP(qPrintable(decoded.diagnostics.hardwareFallbackReason));
    }
    QVERIFY2(renderError.isEmpty(), qPrintable(renderError));
    QVERIFY(decoded.endOfStream);
    QCOMPARE(rendered, 24U); // More than the decoder's extra-surface reserve.
    QCOMPARE(producer.inputImportCount(), rendered);

    auto seekRequest = request;
    seekRequest.firstFrameIdentity.playbackGeneration = 72;
    seekRequest.start = {.targetPositionMicroseconds = 3'125'000,
                         .timelineOrigin = decoded.diagnostics.timelineOrigin,
                         .performDemuxSeek = true};
    firstRenderedPts.reset();
    auto const sought = decodeVideoFrames(seekRequest, consume);
    QVERIFY2(sought.isSuccess(), qPrintable(sought.error));
    QVERIFY2(renderError.isEmpty(), qPrintable(renderError));
    QVERIFY(sought.endOfStream);
    QCOMPARE(firstRenderedPts, std::optional<std::int64_t>(2'000'000)); // Keyframe preroll is intentional.
    QCOMPARE(sought.framesDecoded, 16U);
    QVERIFY(rendered > 24U);
    QCOMPARE(producer.inputImportCount(), rendered);
    QCOMPARE(producer.frameImportDiagnostics().path, VideoFrameImportPath::DirectHardwareSurface);
    QCOMPARE(producer.frameImportDiagnostics().knownCpuDownloadsPerFrame, 0U);
    QCOMPARE(producer.frameImportDiagnostics().knownCpuUploadsPerFrame, 0U);
    QCOMPARE(producer.frameImportDiagnostics().knownGpuCopiesPerFrame, 0U);
#endif
}

void FfmpegFirstFrameTest::continuousVideoToolboxDecodeAndImport() {
#ifndef Q_OS_MACOS
    QSKIP("VideoToolbox decoding is macOS-specific");
#else
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264.mkv");
    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create the Metal graphics domain");
    VideoHardwareDecodeCapability const& hardwareDecode = graphics->videoDecodeCapability();
    QVERIFY2(hardwareDecode.isAvailable(), qPrintable(hardwareDecode.unavailableReason));

    std::vector<std::shared_ptr<DecodedVideoFrame const>> frames;
    FfmpegVideoDecodeResult const decoded = decodeVideoFrames(
        {
            .input = fixture,
            .firstFrameIdentity =
                {
                    .playbackGeneration = 61,
                    .decoderRevision = 1,
                    .frameId = 1,
                },
            .hardwareDecode = hardwareDecode,
            .extraHardwareFrames = static_cast<int>(VideoFrameQueue::capacity + 2),
        },
        [&frames](std::shared_ptr<DecodedVideoFrame const> frame, FfmpegVideoStreamDiagnostics const&) {
            frames.push_back(std::move(frame));
            return true;
        });
    QVERIFY2(decoded.isSuccess(), qPrintable(decoded.error));
    QVERIFY(decoded.endOfStream);
    QVERIFY(decoded.diagnostics.hardwareAccelerated);
    QCOMPARE(decoded.diagnostics.decodePath, QStringLiteral("VideoToolbox"));
    QCOMPARE(frames.size(), std::size_t(3));

    GraphicsDeviceExecutionScope execution = graphics->acquireExecutionScope();
    DecodedVideoSource source(std::move(frames[0]), VideoTargetReadback::Disabled);
    LibplaceboDecodedVideoProducer producer(*graphics, source, VideoTargetReadback::Disabled);
    QRhi& rhi = graphics->rhi();

    for (std::size_t index = 0; index < frames.size(); ++index) {
        if (index > 0) {
            source.setFrame(std::move(frames[index]));
        }
        RenderedVideoSurfaceState const state =
            surfaceState(*graphics, source.contentRevision(), 203.0f, source.currentFrame()->geometry().visibleSize);
        QCOMPARE(producer.ensureSurface(state), VideoOperationResult::Ready);

        QRhiCommandBuffer* commandBuffer = nullptr;
        QCOMPARE(rhi.beginOffscreenFrame(&commandBuffer), QRhi::FrameOpSuccess);
        QVERIFY(commandBuffer);
        QCOMPARE(producer.render(*commandBuffer, state), VideoOperationResult::Ready);
        QCOMPARE(producer.prepareForComposition(*commandBuffer), VideoOperationResult::Ready);
        QCOMPARE(rhi.endOffscreenFrame(), QRhi::FrameOpSuccess);
        producer.submissionAccepted();
        producer.commitPendingRender();
    }

    QCOMPARE(producer.inputImportCount(), 3U);
    QCOMPARE(producer.frameImportDiagnostics().path, VideoFrameImportPath::DirectHardwareSurface);
    QCOMPARE(producer.frameImportDiagnostics().knownGpuCopiesPerFrame, 0U);
#endif
}

void FfmpegFirstFrameTest::continuousD3d11DecodeRetainsBoundedFrames() {
#ifndef Q_OS_WIN
    QSKIP("D3D11VA decoding is Windows-specific");
#else
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264.mkv");
    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create D3D11 graphics domain");
    VideoHardwareDecodeCapability const capability = graphics->videoDecodeCapability();
    if (!capability.isAvailable()) {
        if (qEnvironmentVariableIntValue("SUNPLAYER_REQUIRE_D3D11VA") != 0) {
            QFAIL(qPrintable(
                QStringLiteral("D3D11VA is required by this test run: %1").arg(capability.unavailableReason)));
        }
        QSKIP(qPrintable(capability.unavailableReason));
    }

    std::vector<std::shared_ptr<DecodedVideoFrame const>> frames;
    FfmpegVideoDecodeResult const result = decodeVideoFrames(
        {
            .input = fixture,
            .firstFrameIdentity =
                {
                    .playbackGeneration = 29,
                    .decoderRevision = 5,
                    .frameId = 70,
                },
            .hardwareDecode = capability,
            .extraHardwareFrames = static_cast<int>(VideoFrameQueue::capacity + 2),
        },
        [&frames](std::shared_ptr<DecodedVideoFrame const> frame, FfmpegVideoStreamDiagnostics const&) {
            frames.push_back(std::move(frame));
            return true;
        });

    QVERIFY2(result.isSuccess(), qPrintable(result.error));
    QVERIFY(result.endOfStream);
    QCOMPARE(result.framesDecoded, 3U);
    QCOMPARE(frames.size(), VideoFrameQueue::capacity);
    QVERIFY(result.diagnostics.hardwareAccelerated);
    QCOMPARE(result.diagnostics.decodePath, QStringLiteral("D3D11VA"));
    for (std::size_t index = 0; index < frames.size(); ++index) {
        QVERIFY(frames[index]->storage().isHardware());
        QCOMPARE(frames[index]->identity().frameId, 70U + index);
        QCOMPARE(frames[index]->storage().graphicsDeviceGeneration,
                 std::optional<std::uint64_t>(graphics->generation()));
    }
#endif
}

void FfmpegFirstFrameTest::d3d11HardwareDecodeSafeImport() {
#ifndef Q_OS_WIN
    QSKIP("D3D11VA import is Windows-specific");
#else
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264.mkv");
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/sdr-bt709-h264.toml");
    QByteArray const declaredHash = expectedFixtureHash(manifest);
    QVERIFY2(!declaredHash.isEmpty(), "Fixture manifest has no valid SHA-256");
    QCOMPARE(fixtureHash(fixture), declaredHash);

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create D3D11 graphics domain");
    VideoHardwareDecodeCapability const& hardwareDecode = graphics->videoDecodeCapability();
    if (!hardwareDecode.isAvailable()) {
        QString const reason = QStringLiteral("D3D11VA unavailable: %1").arg(hardwareDecode.unavailableReason);
        if (qEnvironmentVariableIntValue("SUNPLAYER_REQUIRE_D3D11VA") != 0) {
            QFAIL(qPrintable(reason));
        }
        QSKIP(qPrintable(reason));
    }

    FfmpegFirstFrameResult const hardware = decodeFirstVideoFrame(fixture,
                                                                  {
                                                                      .playbackGeneration = 21,
                                                                      .decoderRevision = 1,
                                                                      .frameId = 1,
                                                                  },
                                                                  hardwareDecode);
    QVERIFY2(hardware.isSuccess(), qPrintable(hardware.error));
    QVERIFY(hardware.diagnostics.hardwareAccelerated);
    QCOMPARE(hardware.diagnostics.decodePath, QStringLiteral("D3D11VA"));
    QVERIFY(hardware.diagnostics.hardwareFallbackReason.isEmpty());
    QVERIFY(hardware.diagnostics.containerFormat.contains(QStringLiteral("matroska")));
    QCOMPARE(hardware.diagnostics.decoderName, QStringLiteral("h264"));
    QCOMPARE(hardware.frame->storage().kind, VideoFrameStorageKind::D3D11Surface);
    QCOMPARE(hardware.frame->storage().hardwareFormat, QStringLiteral("d3d11"));
    QCOMPARE(hardware.frame->storage().softwareFormat, QStringLiteral("nv12"));
    QCOMPARE(hardware.frame->storage().graphicsDeviceGeneration, std::optional<std::uint64_t>(graphics->generation()));
    QCOMPARE(hardware.frame->geometry().visibleSize, QSize(640, 360));
    QVERIFY(hardware.frame->geometry().sampleAspectRatioKnown);
    QCOMPARE(hardware.frame->geometry().sampleAspectRatio.numerator, 1);
    QCOMPARE(hardware.frame->geometry().sampleAspectRatio.denominator, 1);
    QVERIFY(hardware.frame->timing().pts);
    QCOMPARE(*hardware.frame->timing().pts, 0);
    QVERIFY(hardware.frame->timing().duration);
    QCOMPARE(*hardware.frame->timing().duration, 250);
    QCOMPARE(hardware.frame->timing().timeBase.numerator, 1);
    QCOMPARE(hardware.frame->timing().timeBase.denominator, 1000);
    QCOMPARE(hardware.frame->timing().timeBase.denominator / *hardware.frame->timing().duration, 4);
    QCOMPARE(hardware.frame->signal().componentDepth, 8);
    QCOMPARE(hardware.frame->signal().colorPrimaries, QStringLiteral("bt709"));
    QCOMPARE(hardware.frame->signal().transferFunction, QStringLiteral("bt709"));
    QCOMPARE(hardware.frame->signal().matrixCoefficients, QStringLiteral("bt709"));
    QCOMPARE(hardware.frame->signal().colorRange, QStringLiteral("tv"));
    QCOMPARE(hardware.frame->signal().chromaLocation, QStringLiteral("left"));

    FfmpegFirstFrameResult const software = decodeFirstVideoFrame(fixture, {
                                                                               .playbackGeneration = 22,
                                                                               .decoderRevision = 1,
                                                                               .frameId = 1,
                                                                           });
    QVERIFY2(software.isSuccess(), qPrintable(software.error));
    QVERIFY(!software.diagnostics.hardwareAccelerated);
    QCOMPARE(software.diagnostics.decodePath, QStringLiteral("Software"));
    QCOMPARE(software.frame->storage().kind, VideoFrameStorageKind::SoftwarePlanes);
    QCOMPARE(software.frame->storage().softwareFormat, QStringLiteral("yuv420p"));

    DecodedFrameCapture hardwareCapture = captureDecodedFrameAtSize(*graphics, hardware.frame, {1280, 720});
    QVERIFY2(hardwareCapture.isSuccess(), qPrintable(hardwareCapture.error));

    auto const freeFrame = [](AVFrame* frame) { av_frame_free(&frame); };
    std::unique_ptr<AVFrame, decltype(freeFrame)> malformedSource(av_frame_clone(&hardware.frame->ffmpegFrame()),
                                                                  freeFrame);
    QVERIFY(malformedSource);
    av_frame_remove_side_data(malformedSource.get(), AV_FRAME_DATA_DOVI_METADATA);
    AVFrameSideData* truncatedDovi = av_frame_new_side_data(malformedSource.get(), AV_FRAME_DATA_DOVI_METADATA, 1);
    QVERIFY(truncatedDovi);
    truncatedDovi->data[0] = 0;

    QString malformedError;
    auto const malformedFrame = DecodedVideoFrame::clone(*malformedSource,
                                                         {
                                                             .playbackGeneration = 23,
                                                             .decoderRevision = 1,
                                                             .frameId = 1,
                                                         },
                                                         hardware.frame->timing().timeBase, graphics->generation(),
                                                         std::nullopt, &malformedError);
    QVERIFY2(malformedFrame, qPrintable(malformedError));
    DecodedFrameCapture const malformedCapture = captureDecodedFrame(*graphics, malformedFrame);
    QVERIFY(!malformedCapture.isSuccess());
    QCOMPARE(malformedCapture.input.failure, VideoFrameImportFailure::General);
    QCOMPARE(malformedCapture.producer.failureKind, VideoFailureKind::General);
    QVERIFY(malformedCapture.error.contains(QStringLiteral("Dolby Vision metadata is truncated")));

    DecodedFrameCapture softwareCapture = captureDecodedFrameAtSize(*graphics, software.frame, {1280, 720});
    QVERIFY2(softwareCapture.isSuccess(), qPrintable(softwareCapture.error));
    QCOMPARE(hardwareCapture.readback.format, QRhiTexture::RGBA16F);
    QCOMPARE(hardwareCapture.readback.pixelSize, QSize(1280, 720));
    QCOMPARE(softwareCapture.readback.pixelSize, hardwareCapture.readback.pixelSize);

    QCOMPARE(hardwareCapture.input.path, VideoFrameImportPath::SameDeviceGpuCopy);
    QCOMPARE(hardwareCapture.input.knownCpuDownloadsPerFrame, 0U);
    QCOMPARE(hardwareCapture.input.knownCpuUploadsPerFrame, 0U);
    QCOMPARE(hardwareCapture.input.knownGpuCopiesPerFrame, 1U);
    QVERIFY(hardwareCapture.input.fallbackReason.contains(QStringLiteral("padding")));
    QVERIFY(hardwareCapture.input.nativeResource.contains(QStringLiteral("NV12")));
    QVERIFY(hardwareCapture.producer.inputPath.contains(QStringLiteral("same-device GPU copy")));
    QCOMPARE(hardwareCapture.producer.knownInputCpuTransfersPerInputFrame, 0U);
    QCOMPARE(hardwareCapture.producer.knownInputGpuCopiesPerInputFrame, 1U);
    QCOMPARE(hardwareCapture.producer.target.outputPath, VideoOutputPath::DirectRenderTarget);
    QCOMPARE(hardwareCapture.producer.target.knownOutputGpuCopiesPerRender, 0U);
    QCOMPARE(hardwareCapture.producer.target.knownOutputCpuTransfersPerRender, 0U);
    QVERIFY(!hardwareCapture.producer.target.synchronizationMode.isEmpty());

    std::unique_ptr<GraphicsDeviceDomain> incompatibleGraphics = createDeviceDomain();
    QVERIFY2(incompatibleGraphics, "Could not create second D3D11 graphics domain");
    DecodedFrameCapture const incompatibleCapture = captureDecodedFrame(*incompatibleGraphics, hardware.frame);
    QVERIFY(!incompatibleCapture.isSuccess());
    QCOMPARE(incompatibleCapture.input.path, VideoFrameImportPath::Unavailable);
    QCOMPARE(incompatibleCapture.producer.failureKind, VideoFailureKind::HardwareFrameImportUnavailable);
    QVERIFY(incompatibleCapture.error.contains(QStringLiteral("stale graphics-device generation")));

    constexpr std::array samplePoints{
        QPoint{100, 90}, QPoint{320, 90}, QPoint{540, 90}, QPoint{100, 270}, QPoint{320, 270}, QPoint{540, 270},
    };
    for (QPoint const& sample : samplePoints) {
        FloatPixel const hardwarePixel = pixel(hardwareCapture.readback, sample.x(), sample.y());
        FloatPixel const softwarePixel = pixel(softwareCapture.readback, sample.x(), sample.y());
        compareNear(hardwarePixel.red, softwarePixel.red, 0.03f);
        compareNear(hardwarePixel.green, softwarePixel.green, 0.03f);
        compareNear(hardwarePixel.blue, softwarePixel.blue, 0.03f);
        compareNear(hardwarePixel.alpha, 1.0f, 0.002f);
    }
    compareBorder(hardwareCapture.readback, softwareCapture.readback, 0.035f);

    std::unique_ptr<AVFrame, decltype(freeFrame)> croppedHardwareSource(av_frame_clone(&hardware.frame->ffmpegFrame()),
                                                                        freeFrame);
    std::unique_ptr<AVFrame, decltype(freeFrame)> croppedSoftwareSource(av_frame_clone(&software.frame->ffmpegFrame()),
                                                                        freeFrame);
    QVERIFY(croppedHardwareSource);
    QVERIFY(croppedSoftwareSource);
    for (AVFrame* cropped : {croppedHardwareSource.get(), croppedSoftwareSource.get()}) {
        cropped->crop_left = 2;
        cropped->crop_top = 2;
        cropped->crop_right = 2;
        cropped->crop_bottom = 2;
    }

    QString croppedError;
    std::shared_ptr<DecodedVideoFrame const> const croppedHardwareFrame = DecodedVideoFrame::clone(
        *croppedHardwareSource,
        {
            .playbackGeneration = 26,
            .decoderRevision = 1,
            .frameId = 1,
        },
        hardware.frame->timing().timeBase, graphics->generation(), std::nullopt, &croppedError);
    QVERIFY2(croppedHardwareFrame, qPrintable(croppedError));
    std::shared_ptr<DecodedVideoFrame const> const croppedSoftwareFrame =
        DecodedVideoFrame::clone(*croppedSoftwareSource,
                                 {
                                     .playbackGeneration = 27,
                                     .decoderRevision = 1,
                                     .frameId = 1,
                                 },
                                 software.frame->timing().timeBase, std::nullopt, std::nullopt, &croppedError);
    QVERIFY2(croppedSoftwareFrame, qPrintable(croppedError));
    QCOMPARE(croppedHardwareFrame->geometry().visibleSize, QSize(636, 356));

    DecodedFrameCapture const croppedHardwareCapture =
        captureDecodedFrameAtSize(*graphics, croppedHardwareFrame, {1272, 712});
    QVERIFY2(croppedHardwareCapture.isSuccess(), qPrintable(croppedHardwareCapture.error));
    DecodedFrameCapture const croppedSoftwareCapture =
        captureDecodedFrameAtSize(*graphics, croppedSoftwareFrame, {1272, 712});
    QVERIFY2(croppedSoftwareCapture.isSuccess(), qPrintable(croppedSoftwareCapture.error));
    QCOMPARE(croppedHardwareCapture.input.path, VideoFrameImportPath::SameDeviceGpuCopy);
    QCOMPARE(croppedHardwareCapture.input.knownGpuCopiesPerFrame, 1U);
    QVERIFY(croppedHardwareCapture.input.nativeResource.contains(QStringLiteral("crop 2,2")));
    QVERIFY(croppedHardwareCapture.input.nativeResource.contains(QStringLiteral("636x356")));
    compareBorder(croppedHardwareCapture.readback, croppedSoftwareCapture.readback, 0.035f);
    constexpr std::array cropSensitivePoints{QPoint{424, 200}, QPoint{850, 200}, QPoint{200, 358}};
    for (QPoint const& sample : cropSensitivePoints) {
        FloatPixel const hardwarePixel = pixel(croppedHardwareCapture.readback, sample.x(), sample.y());
        FloatPixel const softwarePixel = pixel(croppedSoftwareCapture.readback, sample.x(), sample.y());
        compareNear(hardwarePixel.red, softwarePixel.red, 0.035f);
        compareNear(hardwarePixel.green, softwarePixel.green, 0.035f);
        compareNear(hardwarePixel.blue, softwarePixel.blue, 0.035f);
    }

    croppedHardwareSource->crop_right = 1;
    std::shared_ptr<DecodedVideoFrame const> const oddWidthHardwareFrame = DecodedVideoFrame::clone(
        *croppedHardwareSource,
        {
            .playbackGeneration = 28,
            .decoderRevision = 1,
            .frameId = 1,
        },
        hardware.frame->timing().timeBase, graphics->generation(), std::nullopt, &croppedError);
    QVERIFY2(oddWidthHardwareFrame, qPrintable(croppedError));
    QCOMPARE(oddWidthHardwareFrame->geometry().visibleSize, QSize(637, 356));
    DecodedFrameCapture const oddWidthCapture = captureDecodedFrame(*graphics, oddWidthHardwareFrame);
    QVERIFY(!oddWidthCapture.isSuccess());
    QCOMPARE(oddWidthCapture.input.failure, VideoFrameImportFailure::NativeHardwareImportUnavailable);
    QVERIFY(oddWidthCapture.error.contains(QStringLiteral("visible rectangle is not chroma-aligned")));
#endif
}

void FfmpegFirstFrameTest::d3d11P010HardwareDecodeSafeImport() {
#ifndef Q_OS_WIN
    QSKIP("D3D11VA P010 import is Windows-specific");
#else
    QString const fixture = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/hdr10-pq-hevc.hevc");
    QString const manifest = QStringLiteral(SUNPLAYER_TEST_FIXTURE_DIR "/media/hdr10-pq-hevc.toml");
    QCOMPARE(fixtureHash(fixture), expectedFixtureHash(manifest));

    std::unique_ptr<GraphicsDeviceDomain> graphics = createDeviceDomain();
    QVERIFY2(graphics, "Could not create D3D11 graphics domain");
    VideoHardwareDecodeCapability const& hardwareDecode = graphics->videoDecodeCapability();
    if (!hardwareDecode.isAvailable()) {
        QString const reason = QStringLiteral("D3D11VA unavailable: %1").arg(hardwareDecode.unavailableReason);
        if (qEnvironmentVariableIntValue("SUNPLAYER_REQUIRE_D3D11VA") != 0) {
            QFAIL(qPrintable(reason));
        }
        QSKIP(qPrintable(reason));
    }

    FfmpegFirstFrameResult const hardware = decodeFirstVideoFrame(fixture,
                                                                  {
                                                                      .playbackGeneration = 24,
                                                                      .decoderRevision = 1,
                                                                      .frameId = 1,
                                                                  },
                                                                  hardwareDecode);
    QVERIFY2(hardware.isSuccess(), qPrintable(hardware.error));
    QVERIFY(hardware.diagnostics.hardwareAccelerated);
    QCOMPARE(hardware.diagnostics.decodePath, QStringLiteral("D3D11VA"));
    QCOMPARE(hardware.frame->storage().kind, VideoFrameStorageKind::D3D11Surface);
    QCOMPARE(hardware.frame->storage().softwareFormat, QStringLiteral("p010le"));
    QCOMPARE(hardware.frame->signal().componentDepth, 10);

    FfmpegFirstFrameResult const software = decodeFirstVideoFrame(fixture, {
                                                                               .playbackGeneration = 25,
                                                                               .decoderRevision = 1,
                                                                               .frameId = 1,
                                                                           });
    QVERIFY2(software.isSuccess(), qPrintable(software.error));
    QVERIFY(!software.diagnostics.hardwareAccelerated);

    DecodedFrameCapture const hardwareCapture = captureDecodedFrameAtSize(*graphics, hardware.frame, {512, 288});
    QVERIFY2(hardwareCapture.isSuccess(), qPrintable(hardwareCapture.error));
    DecodedFrameCapture const softwareCapture = captureDecodedFrameAtSize(*graphics, software.frame, {512, 288});
    QVERIFY2(softwareCapture.isSuccess(), qPrintable(softwareCapture.error));

    QCOMPARE(hardwareCapture.input.path, VideoFrameImportPath::SameDeviceGpuCopy);
    QCOMPARE(hardwareCapture.input.knownCpuDownloadsPerFrame, 0U);
    QCOMPARE(hardwareCapture.input.knownCpuUploadsPerFrame, 0U);
    QCOMPARE(hardwareCapture.input.knownGpuCopiesPerFrame, 1U);
    QVERIFY(hardwareCapture.input.fallbackReason.contains(QStringLiteral("padding")));
    QVERIFY(hardwareCapture.input.nativeResource.contains(QStringLiteral("P010")));
    QVERIFY(hardwareCapture.input.nativeResource.contains(QStringLiteral("256x144")));
    QCOMPARE(hardwareCapture.producer.knownInputCpuTransfersPerInputFrame, 0U);
    QCOMPARE(hardwareCapture.producer.knownInputGpuCopiesPerInputFrame, 1U);
    compareBorder(hardwareCapture.readback, softwareCapture.readback, 0.04f);
#endif
}

// Metal and native Wayland require the GUI application lifecycle.
// Windows offscreen D3D11 remains independent of a window system.
#if defined(Q_OS_MACOS) || defined(Q_OS_LINUX)
QTEST_MAIN(FfmpegFirstFrameTest)
#else
QTEST_GUILESS_MAIN(FfmpegFirstFrameTest)
#endif
#include "tst_FfmpegFirstFrame.moc"
