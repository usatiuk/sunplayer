#include "graphics/backends/VulkanGraphicsDeviceDomain.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include <QLibraryInfo>
#include <QVersionNumber>
#include <QVulkanFunctions>
#include <QVulkanInstance>
#include <QWindow>
#include <libplacebo/vulkan.h>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <vulkan/vulkan.h>
#include <xf86drm.h>

extern "C" {
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
}

#include "diagnostics/LogCategories.h"
#include "graphics/GraphicsDeviceDomain.h"
#include "graphics/backends/VulkanLibplaceboFrameImporter.h"
#include "graphics/backends/VulkanLibplaceboVideoTarget.h"
#include "media/FfmpegHardwareDevice.h"
#include "video/QrhiVideoTarget.h"
#include "video/libplacebo/LibplaceboFrameImporter.h"

namespace {
constexpr std::array dmaBufExtensions{
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
    VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
    VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
};

VideoHardwareDecodeCapability createVideoDecodeCapability(QVulkanFunctions& functions, VkPhysicalDevice physicalDevice,
                                                          pl_gpu gpu, bool hasDrmProperties, std::uint64_t generation) {
    auto const unavailable = [](QString reason) {
        return VideoHardwareDecodeCapability{.device = {}, .unavailableReason = std::move(reason)};
    };
    if (!(gpu->import_caps.tex & PL_HANDLE_DMA_BUF)) {
        return unavailable(QStringLiteral("The Vulkan device cannot import DRM PRIME dma-buf textures"));
    }
    if (!hasDrmProperties) {
        return unavailable(QStringLiteral("Vulkan does not expose a DRM render-device identity"));
    }
    VkPhysicalDeviceDrmPropertiesEXT drmProperties{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT,
    };
    VkPhysicalDeviceProperties2 properties{
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
        .pNext = &drmProperties,
    };
    functions.vkGetPhysicalDeviceProperties2(physicalDevice, &properties);
    if (!drmProperties.hasRender) {
        return unavailable(QStringLiteral("The Vulkan device has no DRM render node"));
    }
    dev_t const deviceId = makedev(drmProperties.renderMajor, drmProperties.renderMinor);
    drmDevicePtr drmDevice = nullptr;
    int const drmStatus = drmGetDeviceFromDevId(deviceId, 0, &drmDevice);
    if (drmStatus < 0) {
        return unavailable(QStringLiteral("Could not resolve Vulkan DRM render node %1:%2: %3")
                               .arg(drmProperties.renderMajor)
                               .arg(drmProperties.renderMinor)
                               .arg(QString::fromLocal8Bit(std::strerror(-drmStatus))));
    }
    QString const renderNode = (drmDevice->available_nodes & (1 << DRM_NODE_RENDER))
                                   ? QString::fromLocal8Bit(drmDevice->nodes[DRM_NODE_RENDER])
                                   : QString();
    drmFreeDevice(&drmDevice);
    struct stat nodeState{};
    QByteArray const nativeNode = renderNode.toLocal8Bit();
    if (renderNode.isEmpty() || stat(nativeNode.constData(), &nodeState) != 0 || !S_ISCHR(nodeState.st_mode) ||
        major(nodeState.st_rdev) != drmProperties.renderMajor ||
        minor(nodeState.st_rdev) != drmProperties.renderMinor) {
        return unavailable(QStringLiteral("No matching DRM render node for the Vulkan device"));
    }
    AVBufferRef* device = nullptr;
    int const status = av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_VAAPI, nativeNode.constData(), nullptr, 0);
    if (status < 0) {
        char error[AV_ERROR_MAX_STRING_SIZE]{};
        av_strerror(status, error, sizeof(error));
        return unavailable(
            QStringLiteral("Could not initialize VAAPI on %1: %2").arg(renderNode, QString::fromUtf8(error)));
    }
    auto retainedDevice = FfmpegHardwareDevice::adopt(device, generation, QStringLiteral("VAAPI"));
    Q_ASSERT(retainedDevice);
    qCInfo(sunplayerLogGraphics).noquote()
        << "event=vaapi.device" << "renderNode=" + renderNode << "generation=" + QString::number(generation);
    return {.device = std::move(retainedDevice), .unavailableReason = {}};
}

struct VulkanExecutionState {
    std::recursive_mutex mutex;
};

void lockQueue(void* opaque, std::uint32_t, std::uint32_t) { static_cast<VulkanExecutionState*>(opaque)->mutex.lock(); }

void unlockQueue(void* opaque, std::uint32_t, std::uint32_t) {
    static_cast<VulkanExecutionState*>(opaque)->mutex.unlock();
}

void unlockGraphicsExecution(void* opaque) { static_cast<VulkanExecutionState*>(opaque)->mutex.unlock(); }

void logLibplacebo(void*, enum pl_log_level level, char const* message) {
    switch (level) {
    case PL_LOG_FATAL:
    case PL_LOG_ERR:
        qCCritical(sunplayerLogGraphics).noquote() << "libplacebo:" << message;
        break;
    case PL_LOG_WARN:
        qCWarning(sunplayerLogGraphics).noquote() << "libplacebo:" << message;
        break;
    case PL_LOG_INFO:
        qCInfo(sunplayerLogGraphics).noquote() << "libplacebo:" << message;
        break;
    case PL_LOG_DEBUG:
    case PL_LOG_TRACE:
        qCDebug(sunplayerLogGraphics).noquote() << "libplacebo:" << message;
        break;
    case PL_LOG_NONE:
        break;
    }
}

class VulkanGraphicsDeviceDomain final : public GraphicsDeviceDomain {
  public:
    explicit VulkanGraphicsDeviceDomain(QWindow& window) {
        QVulkanInstance* const instance = window.vulkanInstance();
        if (!instance || !instance->isValid()) {
            qCCritical(sunplayerLogGraphics, "The presentation window has no valid Vulkan instance");
            return;
        }
        m_instance = instance;

        QRhiVulkanInitParams parameters;
        parameters.inst = instance;
        parameters.window = &window;
        // Vulkan 1.3 makes synchronization2 available to libplacebo's
        // external-image handoff without a custom device-feature chain.
        for (char const* extension : dmaBufExtensions) {
            parameters.deviceExtensions.append(extension);
        }
        m_rhi.reset(QRhi::create(QRhi::Vulkan, &parameters));
        if (!m_rhi) {
            return;
        }

        auto const* const native = static_cast<QRhiVulkanNativeHandles const*>(m_rhi->nativeHandles());
        if (!native || !native->inst || native->inst != instance || native->physDev == VK_NULL_HANDLE ||
            native->dev == VK_NULL_HANDLE || native->gfxQueue == VK_NULL_HANDLE) {
            qCCritical(sunplayerLogGraphics, "QRhi did not expose one complete Vulkan device domain");
            return;
        }
        if (native->gfxQueueIdx != 0) {
            qCCritical(sunplayerLogGraphics, "QRhi selected unsupported Vulkan queue index %u", native->gfxQueueIdx);
            return;
        }

        QVulkanFunctions* const vulkanFunctions = instance->functions();
        QVulkanDeviceFunctions* const deviceFunctions = instance->deviceFunctions(native->dev);
        if (!vulkanFunctions || !deviceFunctions) {
            qCCritical(sunplayerLogGraphics, "Qt did not expose Vulkan instance/device functions");
            return;
        }
        m_deviceFunctions = deviceFunctions;
        // Qt enables supported requested extensions. Mirror that exact
        // subset when importing its device; unsupported names remain optional.
        std::uint32_t extensionCount = 0;
        if (vulkanFunctions->vkEnumerateDeviceExtensionProperties(native->physDev, nullptr, &extensionCount, nullptr) !=
            VK_SUCCESS) {
            return;
        }
        std::vector<VkExtensionProperties> extensions(extensionCount);
        if (vulkanFunctions->vkEnumerateDeviceExtensionProperties(native->physDev, nullptr, &extensionCount,
                                                                  extensions.data()) != VK_SUCCESS) {
            return;
        }
        auto const supportsExtension = [&extensions](char const* name) {
            return std::any_of(extensions.begin(), extensions.end(), [name](auto const& extension) {
                return std::strcmp(extension.extensionName, name) == 0;
            });
        };
        std::vector<char const*> enabledExtensions;
        for (char const* extension : dmaBufExtensions) {
            if (supportsExtension(extension)) {
                enabledExtensions.push_back(extension);
            }
        }
        VkPhysicalDeviceProperties physicalDeviceProperties{};
        vulkanFunctions->vkGetPhysicalDeviceProperties(native->physDev, &physicalDeviceProperties);
        if (physicalDeviceProperties.apiVersion < VK_API_VERSION_1_3) {
            qCCritical(sunplayerLogGraphics, "QRhi selected a physical device below Vulkan 1.3");
            return;
        }

        std::uint32_t queueFamilyCount = 0;
        vulkanFunctions->vkGetPhysicalDeviceQueueFamilyProperties(native->physDev, &queueFamilyCount, nullptr);
        if (native->gfxQueueFamilyIdx >= queueFamilyCount) {
            qCCritical(sunplayerLogGraphics, "QRhi selected invalid Vulkan queue family %u", native->gfxQueueFamilyIdx);
            return;
        }
        std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
        vulkanFunctions->vkGetPhysicalDeviceQueueFamilyProperties(native->physDev, &queueFamilyCount,
                                                                  queueFamilies.data());
        VkQueueFlags const requiredQueueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        if ((queueFamilies[native->gfxQueueFamilyIdx].queueFlags & requiredQueueFlags) != requiredQueueFlags) {
            qCCritical(sunplayerLogGraphics, "QRhi selected a Vulkan graphics queue without compute support");
            return;
        }

        VkPhysicalDeviceVulkan13Features enabledFeatures13{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        };
        VkPhysicalDeviceVulkan12Features enabledFeatures12{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
            .pNext = &enabledFeatures13,
        };
        VkPhysicalDeviceVulkan11Features enabledFeatures11{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
            .pNext = &enabledFeatures12,
        };
        VkPhysicalDeviceFeatures2 enabledFeatures{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
            .pNext = &enabledFeatures11,
        };
        vulkanFunctions->vkGetPhysicalDeviceFeatures2(native->physDev, &enabledFeatures);
        if (!enabledFeatures12.hostQueryReset || !enabledFeatures12.timelineSemaphore ||
            !enabledFeatures13.synchronization2) {
            qCCritical(sunplayerLogGraphics, "The selected Vulkan device lacks QRhi/libplacebo features");
            return;
        }
        // Qt enables every reported core 1.0-1.3 feature except these
        // two robustness options when it creates QRhi's device. Mirror that
        // exact enabled subset instead of claiming unsupported device state.
        enabledFeatures.features.robustBufferAccess = VK_FALSE;
        enabledFeatures13.robustImageAccess = VK_FALSE;
        m_graphicsQueueFamily = native->gfxQueueFamilyIdx;
        m_graphicsQueue = native->gfxQueue;
        m_physicalDevice = native->physDev;
        pl_log_params logParameters{};
        logParameters.log_cb = logLibplacebo;
        logParameters.log_level = PL_LOG_WARN;
        m_log = pl_log_create(PL_API_VER, &logParameters);
        if (!m_log) {
            return;
        }

        pl_vulkan_import_params import{};
        import.instance = instance->vkInstance();
        import.get_proc_addr = nullptr;
        import.phys_device = native->physDev;
        import.device = native->dev;
        import.queue_graphics = {
            .index = native->gfxQueueFamilyIdx,
            .count = 1,
        };
        import.features = &enabledFeatures;
        import.lock_queue = lockQueue;
        import.unlock_queue = unlockQueue;
        import.queue_ctx = m_executionState.get();
        import.max_api_version = VK_API_VERSION_1_3;
        import.extensions = enabledExtensions.data();
        import.num_extensions = static_cast<int>(enabledExtensions.size());
        m_vulkan = pl_vulkan_import(m_log, &import);
        if (!m_vulkan) {
            return;
        }

        m_libplacebo = {
            .log = m_log,
            .gpu = m_vulkan->gpu,
        };
        m_videoDecode =
            createVideoDecodeCapability(*vulkanFunctions, native->physDev, m_libplacebo.gpu,
                                        supportsExtension(VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME), generation());
        if (!m_videoDecode.isAvailable()) {
            qCInfo(sunplayerLogGraphics).noquote() << "event=vaapi.unavailable" << m_videoDecode.unavailableReason;
        }
        m_diagnostics.backend = GraphicsBackend::Vulkan;
        m_diagnostics.backendName = QString::fromLatin1(m_rhi->backendName());
        m_diagnostics.nativeApi = QStringLiteral("Vulkan 1.3");
        m_diagnostics.adapterName = QString::fromUtf8(m_rhi->driverInfo().deviceName);
        if (m_diagnostics.adapterName.isEmpty()) {
            m_diagnostics.adapterName = QStringLiteral("Unknown adapter");
        }
        Q_ASSERT(m_diagnostics.isValid());
    }

    ~VulkanGraphicsDeviceDomain() override {
        pl_vulkan_destroy(&m_vulkan);
        pl_log_destroy(&m_log);
    }

    QRhi& rhi() const override {
        Q_ASSERT(m_rhi);
        return *m_rhi;
    }

    GraphicsDeviceDiagnostics const& diagnostics() const override {
        Q_ASSERT(m_diagnostics.isValid());
        return m_diagnostics;
    }

    LibplaceboGraphicsContext const& libplaceboContext() const override {
        Q_ASSERT(m_libplacebo.isValid());
        return m_libplacebo;
    }

    VideoHardwareDecodeCapability const& videoDecodeCapability() const override { return m_videoDecode; }

    GraphicsDeviceExecutionScope acquireExecutionScope() override {
        m_executionState->mutex.lock();
        return GraphicsDeviceExecutionScope(m_executionState, unlockGraphicsExecution);
    }

    std::unique_ptr<VideoTargetInterop> createVideoTarget(VideoTargetRequest const& request) override {
        switch (request.producerApi) {
        case VideoProducerApi::Qrhi:
            return std::make_unique<QrhiVideoTarget>(*m_rhi, request.readback);
        case VideoProducerApi::Libplacebo:
            return std::make_unique<VulkanLibplaceboVideoTarget>(
                *m_rhi, m_libplacebo.gpu, *m_deviceFunctions, m_graphicsQueue, m_graphicsQueueFamily, request.readback);
        }
        return {};
    }

    std::unique_ptr<LibplaceboHardwareFrameImporter> createHardwareFrameImporter() override {
        return createVulkanLibplaceboFrameImporter(m_libplacebo.gpu);
    }

    bool supportsPresentation(QWindow& window) const override {
        Q_ASSERT(m_instance);
        Q_ASSERT(m_physicalDevice != VK_NULL_HANDLE);
        return m_instance->supportsPresent(m_physicalDevice, m_graphicsQueueFamily, &window);
    }

    bool supportsHdr10Presentation(QWindow& window) const override {
        Q_ASSERT(m_instance);
        Q_ASSERT(m_physicalDevice != VK_NULL_HANDLE);
        VkSurfaceKHR const surface = QVulkanInstance::surfaceForWindow(&window);
        if (surface == VK_NULL_HANDLE) {
            return false;
        }

        auto const getSurfaceFormats = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceFormatsKHR>(
            m_instance->getInstanceProcAddr("vkGetPhysicalDeviceSurfaceFormatsKHR"));
        if (!getSurfaceFormats) {
            return false;
        }

        std::uint32_t formatCount = 0;
        if (getSurfaceFormats(m_physicalDevice, surface, &formatCount, nullptr) != VK_SUCCESS) {
            return false;
        }
        std::vector<VkSurfaceFormatKHR> formats(formatCount);
        if (formatCount != 0 &&
            getSurfaceFormats(m_physicalDevice, surface, &formatCount, formats.data()) != VK_SUCCESS) {
            return false;
        }

        return supportsWaylandHdr10(std::span(formats).first(formatCount), QLibraryInfo::version());
    }

    bool isValid() const { return m_rhi && m_vulkan && m_diagnostics.isValid() && m_libplacebo.isValid(); }

  private:
    std::shared_ptr<VulkanExecutionState> m_executionState = std::make_shared<VulkanExecutionState>();
    std::unique_ptr<QRhi> m_rhi;
    QVulkanInstance* m_instance = nullptr;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    pl_log m_log = nullptr;
    pl_vulkan m_vulkan = nullptr;
    QVulkanDeviceFunctions* m_deviceFunctions = nullptr;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    LibplaceboGraphicsContext m_libplacebo;
    VideoHardwareDecodeCapability m_videoDecode;
    GraphicsDeviceDiagnostics m_diagnostics;
    std::uint32_t m_graphicsQueueFamily = 0;
};
} // namespace

bool supportsWaylandHdr10(std::span<VkSurfaceFormatKHR const> formats, QVersionNumber const& qtVersion) {
    // QRhi selects the first HDR10 match before looking for pass-through on
    // that exact format. Once Linux requires Qt 6.11.1 or newer, drop the
    // version check and A2R10 branch; keep the pass-through check for A2B10.
    bool const acceptsA2R10 = qtVersion < QVersionNumber(6, 11, 1);
    auto const selected = std::ranges::find_if(formats, [acceptsA2R10](VkSurfaceFormatKHR const& entry) {
        return entry.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT &&
               (entry.format == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ||
                (acceptsA2R10 && entry.format == VK_FORMAT_A2R10G10B10_UNORM_PACK32));
    });
    return selected != formats.end() && std::ranges::any_of(formats, [selected](VkSurfaceFormatKHR const& entry) {
               return entry.format == selected->format && entry.colorSpace == VK_COLOR_SPACE_PASS_THROUGH_EXT;
           });
}

std::unique_ptr<GraphicsDeviceDomain> createVulkanGraphicsDeviceDomain(QWindow& window) {
    auto domain = std::make_unique<VulkanGraphicsDeviceDomain>(window);
    if (!domain->isValid()) {
        return {};
    }
    return domain;
}
