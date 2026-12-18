#include <QtTest>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavcodec/bsf.h>
#include <libavformat/avformat.h>
#include <libavutil/hwcontext.h>
#ifdef Q_OS_LINUX
#include <libavutil/hwcontext_drm.h>
#include <libavutil/hwcontext_vaapi.h>
#elif defined(Q_OS_MACOS)
#include <libavutil/hwcontext_videotoolbox.h>
#endif
#include <libswresample/swresample.h>
}

#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

class FfmpegDependencyTest final : public QObject {
    Q_OBJECT

  public:
    static void initMain() {
#ifdef Q_OS_WIN
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
#endif
    }

  private slots:
    void pinnedMinimalFeatureSet();
    void advertisedContainerDemuxersAvailable();
};

void FfmpegDependencyTest::pinnedMinimalFeatureSet() {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    QCOMPARE(LIBAVFORMAT_VERSION_MAJOR, 63);
    QCOMPARE(LIBAVCODEC_VERSION_MAJOR, 63);
    QCOMPARE(LIBAVUTIL_VERSION_MAJOR, 61);
    QCOMPARE(LIBSWRESAMPLE_VERSION_MAJOR, 7);
    QVERIFY(av_bsf_get_by_name("dovi_split"));
#elif defined(Q_OS_LINUX)
    QCOMPARE(LIBAVFORMAT_VERSION_MAJOR, 62);
    QCOMPARE(LIBAVCODEC_VERSION_MAJOR, 62);
    QCOMPARE(LIBAVUTIL_VERSION_MAJOR, 60);
    QCOMPARE(LIBSWRESAMPLE_VERSION_MAJOR, 6);
#endif
    QCOMPARE(avformat_version(), static_cast<unsigned int>(LIBAVFORMAT_VERSION_INT));
    QCOMPARE(avcodec_version(), static_cast<unsigned int>(LIBAVCODEC_VERSION_INT));
    QCOMPARE(avutil_version(), static_cast<unsigned int>(LIBAVUTIL_VERSION_INT));
    QCOMPARE(swresample_version(), static_cast<unsigned int>(LIBSWRESAMPLE_VERSION_INT));

#ifdef Q_OS_WIN
    QVERIFY(QString::fromLatin1(avformat_configuration()).contains(QStringLiteral("--enable-schannel")));
    QString const configuration = QString::fromLatin1(avcodec_configuration());
    QVERIFY(configuration.contains(QStringLiteral("--enable-d3d11va")));
    QVERIFY(configuration.contains(QStringLiteral("--disable-vulkan")));
    QVERIFY(configuration.contains(QStringLiteral("--disable-swscale")));
    QCOMPARE(av_hwdevice_find_type_by_name("d3d11va"), AV_HWDEVICE_TYPE_D3D11VA);
#elif defined(Q_OS_LINUX)
    QVERIFY(sizeof(AVVAAPIDeviceContext) > 0);
    QVERIFY(sizeof(AVDRMFrameDescriptor) > 0);
    QCOMPARE(av_hwdevice_find_type_by_name("vaapi"), AV_HWDEVICE_TYPE_VAAPI);
    QCOMPARE(av_hwdevice_find_type_by_name("drm"), AV_HWDEVICE_TYPE_DRM);
#elif defined(Q_OS_MACOS)
    QVERIFY(QString::fromLatin1(avformat_configuration()).contains(QStringLiteral("--enable-securetransport")));
    QString const configuration = QString::fromLatin1(avcodec_configuration());
    QVERIFY(sizeof(AVVTFramesContext) > 0);
    QVERIFY(configuration.contains(QStringLiteral("--enable-videotoolbox")));
    QVERIFY(configuration.contains(QStringLiteral("--disable-swscale")));
    QCOMPARE(av_hwdevice_find_type_by_name("videotoolbox"), AV_HWDEVICE_TYPE_VIDEOTOOLBOX);
#else
#error "Define the required FFmpeg hardware facilities for this platform"
#endif
    void* opaque = nullptr;
    QSet<QByteArray> protocols;
    while (auto* protocol = avio_enum_protocols(&opaque, 0)) {
        protocols.insert(protocol);
    }
    for (auto* required : {"http", "https", "tcp", "tls"}) {
        QVERIFY2(protocols.contains(required), required);
    }
    QVERIFY(avcodec_find_decoder(AV_CODEC_ID_H264));
    QVERIFY(avcodec_find_decoder(AV_CODEC_ID_HEVC));
}

void FfmpegDependencyTest::advertisedContainerDemuxersAvailable() {
    // These families back the common standalone video-container extensions
    // advertised by the Windows package manifest.
    for (char const* const demuxer : {"asf", "avi", "flv", "matroska", "mov", "mpeg", "mpegts"}) {
        QVERIFY2(av_find_input_format(demuxer), demuxer);
    }
}

QTEST_APPLESS_MAIN(FfmpegDependencyTest)
#include "tst_FfmpegDependency.moc"
