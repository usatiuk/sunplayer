#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QLabel>
#include <QPersistentModelIndex>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTest>
#include <QToolButton>
#include <QWindow>

#include "app/SettingsWindow.h"
#include "subtitles/SubtitleSettings.h"
#include "video/DecodedVideoSource.h"

class SettingsWindowTest final : public QObject {
    Q_OBJECT

  private slots:
    void selectsRequestedPageAndMirrorsPlayback();
    void editsHdrReferenceWhite();
    void toneMappingFollowsActiveOutput();
    void advancedControlsCollapseWithoutChangingPreferences();
    void applicationSettingsShareOnePage();
    void absolutePqAvailabilityPreservesPreference();
    void editsSubtitleSettingsLive();
    void previewsAndRollsBackTextColor();
    void appliesPresetsAndRestoresDefaults();
};

void SettingsWindowTest::selectsRequestedPageAndMirrorsPlayback() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const tabs = window.findChild<QTabWidget*>(QStringLiteral("settingsTabs"));
    auto* const volume = window.findChild<QSlider*>(QStringLiteral("settingsVolumeSlider"));
    auto* const blanking = window.findChild<QCheckBox*>(QStringLiteral("settingsBlankOtherDisplays"));
    QVERIFY(tabs);
    QVERIFY(volume);
    QVERIFY(blanking);
    window.showPage(SettingsWindow::SubtitlesPage);
    QVERIFY(window.isVisible());
    QCOMPARE(window.windowType(), Qt::Window);
    QCOMPARE(window.windowModality(), Qt::NonModal);
    QVERIFY(!window.windowHandle()->transientParent());
    QVERIFY(!QApplication::activeModalWidget());
    QCOMPARE(tabs->currentIndex(), SettingsWindow::SubtitlesPage);
    window.showMinimized();
    window.showPage(99);
    QVERIFY(!window.isMinimized());
    QCOMPARE(tabs->currentIndex(), SettingsWindow::PlaybackPage);

    QSignalSpy volumeEdits(&window, &SettingsWindow::volumeEdited);
    QSignalSpy blankingEdits(&window, &SettingsWindow::blankOtherDisplaysEdited);
    auto* const hdr10Plus = window.findChild<QCheckBox*>(QStringLiteral("settingsPreferHdr10Plus"));
    QVERIFY(hdr10Plus);
    QSignalSpy preferenceEdits(&window, &SettingsWindow::preferHdr10PlusEdited);
    window.setPlaybackState({.volume = 0.35, .blankingAvailable = true, .blankingEnabled = true});
    QVERIFY(hdr10Plus->isChecked());
    QCOMPARE(preferenceEdits.count(), 0);
    hdr10Plus->setChecked(false);
    QCOMPARE(preferenceEdits.count(), 1);
    QCOMPARE(preferenceEdits.takeFirst().at(0).toBool(), false);
    QCOMPARE(volume->value(), 35);
    QVERIFY(!blanking->isHidden());
    QVERIFY(blanking->isChecked());
    QCOMPARE(volumeEdits.count(), 0);
    QCOMPARE(blankingEdits.count(), 0);

    volume->setValue(42);
    QCOMPARE(volumeEdits.count(), 1);
    QCOMPARE(volumeEdits.takeFirst().at(0).toReal(), 0.42);
    blanking->setChecked(false);
    QCOMPARE(blankingEdits.count(), 1);
    QCOMPARE(blankingEdits.takeFirst().at(0).toBool(), false);
}

void SettingsWindowTest::editsHdrReferenceWhite() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const slider = window.findChild<QSlider*>(QStringLiteral("settingsSourceHdrReferenceWhiteSlider"));
    auto* const spin = window.findChild<QSpinBox*>(QStringLiteral("settingsSourceHdrReferenceWhiteSpin"));
    auto* const low = window.findChild<QPushButton*>(QStringLiteral("settingsSourceHdrReferenceWhitePreset100"));
    auto* const high = window.findChild<QPushButton*>(QStringLiteral("settingsSourceHdrReferenceWhitePreset203"));
    QVERIFY(slider);
    QVERIFY(spin);
    QVERIFY(low);
    QVERIFY(high);
    QCOMPARE(slider->minimum(), DecodedVideoSource::minimumSourceHdrReferenceWhiteNits);
    QCOMPARE(slider->maximum(), DecodedVideoSource::maximumSourceHdrReferenceWhiteNits);
    QCOMPARE(spin->minimum(), slider->minimum());
    QCOMPARE(spin->maximum(), slider->maximum());
    QCOMPARE(slider->value(), DecodedVideoSource::defaultSourceHdrReferenceWhiteNits);
    QCOMPARE(spin->value(), slider->value());
    QSignalSpy edits(&window, &SettingsWindow::sourceHdrReferenceWhiteNitsEdited);
    auto const subtitleBrightness = settings.brightness();
    slider->setValue(145);
    QCOMPARE(spin->value(), 145);
    QCOMPARE(edits.count(), 1);
    QCOMPARE(edits.takeFirst().at(0).toInt(), 145);
    spin->setValue(170);
    QCOMPARE(slider->value(), 170);
    QCOMPARE(edits.count(), 1);
    QCOMPARE(edits.takeFirst().at(0).toInt(), 170);
    low->click();
    QCOMPARE(slider->value(), DecodedVideoSource::minimumSourceHdrReferenceWhiteNits);
    QCOMPARE(spin->value(), slider->value());
    QCOMPARE(edits.count(), 1);
    edits.clear();
    high->click();
    QCOMPARE(slider->value(), DecodedVideoSource::maximumSourceHdrReferenceWhiteNits);
    QCOMPARE(spin->value(), slider->value());
    QCOMPARE(edits.count(), 1);
    edits.clear();
    window.setPlaybackState({.volume = 0.5, .sourceHdrReferenceWhiteNits = 150});
    QCOMPARE(slider->value(), 150);
    QCOMPARE(spin->value(), 150);
    QCOMPARE(edits.count(), 0);
    QCOMPARE(settings.brightness(), subtitleBrightness);
}

void SettingsWindowTest::applicationSettingsShareOnePage() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const tabs = window.findChild<QTabWidget*>(QStringLiteral("settingsTabs"));
    auto* const hideJellyfin = window.findChild<QCheckBox*>(QStringLiteral("settingsHideJellyfin"));
    QVERIFY(tabs);
    QVERIFY(hideJellyfin);
    QCOMPARE(tabs->count(), 3);
    window.showPage(SettingsWindow::ApplicationPage);
    QCOMPARE(tabs->currentIndex(), SettingsWindow::ApplicationPage);
    QVERIFY(tabs->currentWidget()->isAncestorOf(hideJellyfin));
    QVERIFY(!hideJellyfin->isChecked());
    QSignalSpy edits(&window, &SettingsWindow::jellyfinHiddenEdited);
    window.setJellyfinHidden(true);
    QVERIFY(hideJellyfin->isChecked());
    QCOMPARE(edits.count(), 0);
    hideJellyfin->click();
    QCOMPARE(edits.count(), 1);
    QCOMPARE(edits.takeFirst().at(0).toBool(), false);
    auto* const platformSection = new QWidget;
    window.addApplicationSection(*platformSection);
    QCOMPARE(tabs->count(), 3);
    QVERIFY(tabs->currentWidget()->isAncestorOf(platformSection));
}

void SettingsWindowTest::toneMappingFollowsActiveOutput() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const curve = window.findChild<QComboBox*>(QStringLiteral("settingsToneMapping"));
    auto* const label = window.findChild<QLabel*>(QStringLiteral("settingsToneMappingLabel"));
    auto* const peak = window.findChild<QCheckBox*>(QStringLiteral("settingsPeakDetection"));
    QVERIFY(curve && label && peak);
    QSignalSpy edits(&window, &SettingsWindow::toneMappingSettingsEdited);
    SettingsWindow::PlaybackState state;
    QCOMPARE(curve->count(), 3);
    QCOMPARE(curve->currentData().value<VideoToneMappingAlgorithm>(), VideoToneMappingAlgorithm::Bt2446a);
    QVERIFY(peak->isChecked());
    for (bool hdrOutput : {true, false, true, false}) {
        state.hdrPresentationActive = hdrOutput;
        window.setPlaybackState(state);
        QCOMPARE(edits.count(), 0);
        QCOMPARE(curve->count(), hdrOutput ? 2 : 3);
        QVERIFY(label->text().contains(hdrOutput ? QStringLiteral("HDR output") : QStringLiteral("SDR output")));
        QCOMPARE(curve->currentData().value<VideoToneMappingAlgorithm>(),
                 hdrOutput ? state.toneMapping.hdr : state.toneMapping.sdr);
        auto const algorithm =
            curve->currentData().value<VideoToneMappingAlgorithm>() == VideoToneMappingAlgorithm::Bt2390
                ? VideoToneMappingAlgorithm::Spline
                : VideoToneMappingAlgorithm::Bt2390;
        curve->setCurrentIndex(curve->findData(QVariant::fromValue(algorithm)));
        QCOMPARE(edits.count(), 1);
        auto const edited = edits.takeFirst().at(0).value<VideoToneMappingSettings>();
        QCOMPARE(hdrOutput ? edited.hdr : edited.sdr, algorithm);
        QCOMPARE(hdrOutput ? edited.sdr : edited.hdr, hdrOutput ? state.toneMapping.sdr : state.toneMapping.hdr);
        QCOMPARE(edited.peakDetectionEnabled, state.toneMapping.peakDetectionEnabled);
        state.toneMapping = edited;
        peak->setChecked(!peak->isChecked());
        QCOMPARE(edits.count(), 1);
        auto const peakEdited = edits.takeFirst().at(0).value<VideoToneMappingSettings>();
        QCOMPARE(peakEdited.sdr, edited.sdr);
        QCOMPARE(peakEdited.hdr, edited.hdr);
        QCOMPARE(peakEdited.peakDetectionEnabled, !edited.peakDetectionEnabled);
        state.toneMapping = peakEdited;
        QPersistentModelIndex const item(curve->model()->index(0, 0));
        window.setPlaybackState(state);
        QVERIFY(item.isValid());
        QCOMPARE(edits.count(), 0);
    }
}

void SettingsWindowTest::advancedControlsCollapseWithoutChangingPreferences() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const toggle = window.findChild<QToolButton*>(QStringLiteral("settingsAdvancedToggle"));
    auto* const controls = window.findChild<QWidget*>(QStringLiteral("settingsAdvancedControls"));
    QVERIFY(toggle && controls);
    auto* const preference = controls->findChild<QCheckBox*>(QStringLiteral("settingsPreferHdr10Plus"));
    QVERIFY(preference);
    QVERIFY(preference->isChecked());
    QVERIFY(controls->findChild<QComboBox*>(QStringLiteral("settingsToneMapping")));
    QVERIFY(controls->findChild<QCheckBox*>(QStringLiteral("settingsPeakDetection")));
    QVERIFY(controls->findChild<QSlider*>(QStringLiteral("settingsSourceHdrReferenceWhiteSlider")));
    QSignalSpy mappingEdits(&window, &SettingsWindow::toneMappingSettingsEdited);
    QSignalSpy preferenceEdits(&window, &SettingsWindow::preferHdr10PlusEdited);
    QVERIFY(controls->isHidden());
    toggle->click();
    QVERIFY(!controls->isHidden());
    QCOMPARE(toggle->arrowType(), Qt::DownArrow);
    window.setPlaybackState({.preferHdr10Plus = false, .hdrPresentationActive = true});
    QVERIFY(!controls->isHidden());
    QVERIFY(!preference->isChecked());
    toggle->click();
    QVERIFY(controls->isHidden());
    QCOMPARE(toggle->arrowType(), Qt::RightArrow);
    QCOMPARE(mappingEdits.count(), 0);
    QCOMPARE(preferenceEdits.count(), 0);
}

void SettingsWindowTest::absolutePqAvailabilityPreservesPreference() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const absolute = window.findChild<QCheckBox*>(QStringLiteral("settingsAbsolutePq"));
    auto* const status = window.findChild<QLabel*>(QStringLiteral("settingsAbsolutePqStatus"));
    auto* const slider = window.findChild<QSlider*>(QStringLiteral("settingsSourceHdrReferenceWhiteSlider"));
    auto* const spin = window.findChild<QSpinBox*>(QStringLiteral("settingsSourceHdrReferenceWhiteSpin"));
    auto* const low = window.findChild<QPushButton*>(QStringLiteral("settingsSourceHdrReferenceWhitePreset100"));
    auto* const high = window.findChild<QPushButton*>(QStringLiteral("settingsSourceHdrReferenceWhitePreset203"));
    QVERIFY(absolute && status && slider && spin && low && high);
    QVERIFY(!absolute->isChecked());
    QVERIFY(!absolute->isEnabled());
    QSignalSpy edits(&window, &SettingsWindow::absolutePqEnabledEdited);
    QSignalSpy whiteEdits(&window, &SettingsWindow::sourceHdrReferenceWhiteNitsEdited);
    SettingsWindow::PlaybackState state{.sourceHdrReferenceWhiteNits = 150};
    for (bool selected : {false, true}) {
        state.absolutePqEnabled = selected;
        for (bool available : {true, false, true}) {
            state.absolutePqAvailable = available;
            window.setPlaybackState(state);
            QCOMPARE(absolute->isChecked(), selected);
            QCOMPARE(absolute->isEnabled(), available);
#ifdef Q_OS_WIN
            QCOMPARE(status->isHidden(), !(selected && !available));
#else
            QVERIFY(absolute->isHidden());
            QVERIFY(status->isHidden());
#endif
            bool const adaptive = !(selected && available);
            QCOMPARE(slider->isEnabled(), adaptive);
            QCOMPARE(spin->isEnabled(), adaptive);
            QCOMPARE(low->isEnabled(), adaptive);
            QCOMPARE(high->isEnabled(), adaptive);
            QCOMPARE(slider->value(), 150);
            QCOMPARE(spin->value(), 150);
        }
    }
    QCOMPARE(edits.count(), 0);
    QCOMPARE(whiteEdits.count(), 0);
    state.absolutePqAvailable = false;
    window.setPlaybackState(state);
    absolute->click();
    QCOMPARE(edits.count(), 0);
    QVERIFY(absolute->isChecked());
    state.absolutePqAvailable = true;
    window.setPlaybackState(state);
    QVERIFY(absolute->isChecked());
    QVERIFY(!slider->isEnabled());
    absolute->click();
    QCOMPARE(edits.count(), 1);
    QCOMPARE(edits.takeFirst().at(0).toBool(), false);
}

void SettingsWindowTest::editsSubtitleSettingsLive() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const appearance = window.findChild<QComboBox*>(QStringLiteral("subtitleAppearanceMode"));
    auto* const textOpacity = window.findChild<QSpinBox*>(QStringLiteral("subtitleTextOpacity"));
    auto* const backgroundOpacity = window.findChild<QSpinBox*>(QStringLiteral("subtitleBackgroundOpacity"));
    auto* const edgeStyle = window.findChild<QComboBox*>(QStringLiteral("subtitleEdgeStyle"));
    auto* const edgeOpacity = window.findChild<QSpinBox*>(QStringLiteral("subtitleEdgeOpacity"));
    auto* const sizeMode = window.findChild<QComboBox*>(QStringLiteral("subtitleSizeMode"));
    auto* const scale = window.findChild<QSpinBox*>(QStringLiteral("subtitleScale"));
    auto* const positionMode = window.findChild<QComboBox*>(QStringLiteral("subtitlePositionMode"));
    auto* const positionSlider = window.findChild<QSlider*>(QStringLiteral("subtitleVerticalPosition"));
    auto* const position = window.findChild<QSpinBox*>(QStringLiteral("subtitleVerticalPositionSpin"));
    auto* const overallOpacity = window.findChild<QSpinBox*>(QStringLiteral("subtitleOverallOpacitySpin"));
    auto* const brightness = window.findChild<QSlider*>(QStringLiteral("subtitleBrightness"));
    auto* const brightnessSpin = window.findChild<QSpinBox*>(QStringLiteral("subtitleBrightnessSpin"));
    QVERIFY(brightness);
    QVERIFY(brightnessSpin);
    QCOMPARE(brightness->minimum(), 0);
    QCOMPARE(brightness->maximum(), 100);
    QCOMPARE(brightness->value(), 80);
    QCOMPARE(brightnessSpin->value(), 80);
    auto const rasterRevision = settings.rasterRevision();
    brightness->setValue(25);
    QCOMPARE(settings.brightness(), 0.25);
    QCOMPARE(brightnessSpin->value(), 25);
    brightnessSpin->setValue(50);
    QCOMPARE(settings.brightness(), 0.5);
    QCOMPARE(brightness->value(), 50);
    QCOMPARE(settings.rasterRevision(), rasterRevision);
    auto* const warning = window.findChild<QLabel*>(QStringLiteral("subtitleWarning"));
    QVERIFY(appearance);
    QVERIFY(textOpacity);
    QVERIFY(backgroundOpacity);
    QVERIFY(edgeStyle);
    QVERIFY(edgeOpacity);
    QVERIFY(sizeMode);
    QVERIFY(scale);
    QVERIFY(positionMode);
    QVERIFY(positionSlider);
    QVERIFY(position);
    QVERIFY(overallOpacity);
    QVERIFY(warning);

    appearance->setCurrentIndex(1);
    textOpacity->setValue(40);
    backgroundOpacity->setValue(60);
    edgeStyle->setCurrentIndex(2);
    edgeOpacity->setValue(70);
    sizeMode->setCurrentIndex(1);
    scale->setValue(180);
    positionMode->setCurrentIndex(1);
    QCOMPARE(positionSlider->singleStep(), 10);
    QCOMPARE(position->singleStep(), 10);
    position->setValue(75);
    overallOpacity->setValue(0);

    QCOMPARE(settings.appearanceMode(), SubtitleSettings::CustomAppearance);
    QCOMPARE(settings.textOpacity(), 0.4);
    QCOMPARE(settings.backgroundOpacity(), 0.6);
    QCOMPARE(settings.edgeStyle(), SubtitleSettings::Shadow);
    QCOMPARE(settings.edgeOpacity(), 0.7);
    QCOMPARE(settings.sizeMode(), SubtitleSettings::CustomSize);
    QCOMPARE(settings.scale(), 1.8);
    QCOMPARE(settings.positionMode(), SubtitleSettings::CustomPosition);
    QCOMPARE(settings.verticalPosition(), 0.75);
    QCOMPARE(settings.overallOpacity(), 0.0);
    QVERIFY(!warning->isHidden());
    QCOMPARE(warning->text(), QStringLiteral("Subtitles are hidden by overall opacity."));
}

void SettingsWindowTest::previewsAndRollsBackTextColor() {
    SubtitleSettings settings;
    settings.setAppearanceMode(SubtitleSettings::CustomAppearance);
    SettingsWindow window(settings);
    window.showPage(SettingsWindow::SubtitlesPage);
    auto* const textColor = window.findChild<QPushButton*>(QStringLiteral("subtitleTextColor"));
    QVERIFY(textColor);

    QColor const original = settings.textColor();
    QColor const preview(QStringLiteral("#123456"));
    textColor->click();
    auto* const picker = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
    QVERIFY(picker);
    QCOMPARE(picker->parentWidget(), &window);
    QCOMPARE(picker->windowModality(), Qt::WindowModal);
    QCOMPARE(picker->currentColor(), original);
    picker->setCurrentColor(preview);
    QCOMPARE(settings.textColor(), preview);
    picker->reject();
    QCOMPARE(settings.textColor(), original);

    QColor const accepted(QStringLiteral("#ABCDEF"));
    textColor->click();
    auto* const secondPicker = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
    QVERIFY(secondPicker);
    secondPicker->setCurrentColor(accepted);
    QCOMPARE(settings.textColor(), accepted);
    secondPicker->accept();
    QCOMPARE(settings.textColor(), accepted);
}

void SettingsWindowTest::appliesPresetsAndRestoresDefaults() {
    SubtitleSettings settings;
    SettingsWindow window(settings);
    auto* const contrast = window.findChild<QPushButton*>(QStringLiteral("subtitleHighContrastPreset"));
    auto* const restore = window.findChild<QPushButton*>(QStringLiteral("subtitleRestoreDefaults"));
    QVERIFY(contrast);
    QVERIFY(restore);

    contrast->click();
    QCOMPARE(settings.appearanceMode(), SubtitleSettings::CustomAppearance);
    QVERIFY(settings.backgroundEnabled());
    QCOMPARE(settings.backgroundColor(), QColor(Qt::black));

    restore->click();
    QCOMPARE(settings.appearanceMode(), SubtitleSettings::AuthoredAppearance);
    QCOMPARE(settings.sizeMode(), SubtitleSettings::AuthoredSize);
    QCOMPARE(settings.overallOpacity(), 1.0);
}

QTEST_MAIN(SettingsWindowTest)
#include "tst_SettingsWindow.moc"
