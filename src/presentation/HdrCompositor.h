#pragma once

#include <array>
#include <cstddef>
#include <memory>
#include <type_traits>

#include <QSize>

#include "platform/ColorPrimaries.h"
#include "subtitles/SubtitleAppearance.h"

class QRhi;
class QRhiBuffer;
class QRhiCommandBuffer;
class QRhiGraphicsPipeline;
class QRhiRenderPassDescriptor;
class QRhiRenderTarget;
class QRhiSampler;
class QRhiShaderResourceBindings;
class QRhiTexture;

struct alignas(16) HdrCompositorParameters {
    std::array<float, 2> viewportSize{};
    std::array<float, 2> videoOrigin{};
    std::array<float, 2> videoSize{};
    // Maps SDR white into a scene-referred extended-linear target.
    float sdrScale = 1.0f;
    float ndcYUp = 1.0f;
    // Matches PresentationOutputEncoding's stable shader values.
    float outputEncoding = 2.0f;
    float subtitleOpacity = 1.0f;
    float subtitleBrightness = static_cast<float>(SubtitleAppearanceValues{}.brightness);
    float pqPeakHeadroom = 1.0f;
    std::array<float, 4> outputRow0{1.0f, 0.0f, 0.0f, 0.0f};
    std::array<float, 4> outputRow1{0.0f, 1.0f, 0.0f, 0.0f};
    std::array<float, 4> outputRow2{0.0f, 0.0f, 1.0f, 0.0f};

    void setOutputPrimaries(ColorPrimaries const& primaries);
};

static_assert(std::is_standard_layout_v<HdrCompositorParameters>);
static_assert(sizeof(HdrCompositorParameters) == 96);
static_assert(offsetof(HdrCompositorParameters, outputRow0) == 48);
static_assert(offsetof(HdrCompositorParameters, outputRow1) == 64);
static_assert(offsetof(HdrCompositorParameters, outputRow2) == 80);
static_assert(offsetof(HdrCompositorParameters, sdrScale) == 24);
static_assert(offsetof(HdrCompositorParameters, ndcYUp) == 28);
static_assert(offsetof(HdrCompositorParameters, outputEncoding) == 32);
static_assert(offsetof(HdrCompositorParameters, subtitleOpacity) == 36);
static_assert(offsetof(HdrCompositorParameters, subtitleBrightness) == 40);
static_assert(offsetof(HdrCompositorParameters, pqPeakHeadroom) == 44);

// Final presentation pass; source color processing belongs to video producers.
class HdrCompositor final {
  public:
    enum class ResourceResult {
        Ready,
        DeviceLost,
        Unavailable,
    };

    explicit HdrCompositor(QRhi& rhi);
    ~HdrCompositor();

    HdrCompositor(HdrCompositor const&) = delete;
    HdrCompositor& operator=(HdrCompositor const&) = delete;

    ResourceResult initialize(QRhiRenderPassDescriptor& renderPassDescriptor, QRhiTexture* videoTexture,
                              QRhiTexture* subtitleTexture, QRhiTexture& uiTexture);
    ResourceResult setTextures(QRhiTexture* videoTexture, QRhiTexture* subtitleTexture, QRhiTexture& uiTexture);
    void render(QRhiCommandBuffer& commandBuffer, QRhiRenderTarget& renderTarget, QSize const& pixelSize,
                HdrCompositorParameters const& parameters);

  private:
    ResourceResult createBindings(QRhiTexture* videoTexture, QRhiTexture* subtitleTexture, QRhiTexture& uiTexture);

    QRhi& m_rhi;
    std::unique_ptr<QRhiBuffer> m_uniformBuffer;
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiTexture> m_emptyLayerTexture;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    bool m_videoLayerAvailable = false;
    bool m_emptyLayerUploadPending = true;
};
